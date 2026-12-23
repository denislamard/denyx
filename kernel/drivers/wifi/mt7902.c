// kernel/drivers/wifi/mt7902.c : la carte Wi-Fi MediaTek MT7902 (pilote « mt76 » de Linux)
//
// Pour l'instant, ce pilote fait les deux premières étapes du Wi-Fi : trouver la
// carte et lui charger son firmware, puis chercher les réseaux et les afficher. Il
// ne se connecte pas encore, et n'émet aucune trame : il écoute.
//
// La carte est un petit ordinateur (voir mt7902_firmware.h). On lui parle de deux
// façons :
//
//   ses registres     une fenêtre de 1 Mo à l'adresse donnée par le PCI. Suffisant
//                     pour la réveiller, la remettre à zéro et régler les anneaux.
//   des anneaux       tout le reste. Un anneau est un tableau de cases en mémoire
//                     partagée ; chaque case désigne un tampon. Pour émettre, on
//                     remplit une case et on avance un compteur ; la carte lit le
//                     tampon elle-même dans la RAM du PC (« DMA ») et avance le
//                     sien. Pour recevoir, on lui laisse des tampons vides.
//
// La grande différence avec la carte Intel (iwlwifi.c) : l'Intel vient chercher son
// firmware dans notre mémoire, alors qu'ici c'est le pilote qui le POUSSE, morceau
// par morceau, avec des commandes. Il faut donc que les anneaux marchent avant même
// que le firmware tourne : c'est le petit programme en ROM de la carte qui répond.
//
// Le démarrage, dans l'ordre :
//
//   1. Prendre la carte (elle est au firmware ou au pilote, jamais aux deux), lire
//      qui elle est, puis remettre sa partie Wi-Fi à zéro.
//   2. Préparer les anneaux : trois pour émettre (trames, commandes, morceaux de
//      firmware) et deux pour recevoir (messages, trames), puis mettre le DMA en
//      service.
//   3. Charger le correctif : demander le droit (« sémaphore »), annoncer chaque
//      région (adresse, taille, clé), l'envoyer par paquets de 4 Ko, conclure, et
//      rendre le droit.
//   4. Charger le firmware de la même façon, puis donner l'ordre de démarrer.
//   5. Attendre que la carte dise « prête » dans un registre, et lui poser une
//      première vraie question : « qui es-tu ? ». Sa réponse contient son adresse
//      MAC. Le firmware tourne.
//
// Puis la recherche des réseaux :
//
//   6. Préparer la radio : dire au firmware où sont ses réglages d'usine, régler
//      quelques registres, allumer le MAC, donner la liste des canaux permis et
//      déclarer une interface avec notre adresse MAC.
//   7. Demander la recherche. C'est le firmware qui la fait : il passe d'un canal
//      à l'autre et écoute. Chaque annonce de borne qu'il entend nous arrive comme
//      une trame, dans l'anneau de réception des trames ; on la donne à
//      net/wifi_scan.c, qui tient la liste. Un message dit quand c'est fini.
//   8. Afficher la liste, et éteindre le MAC en attendant la suite.
//
// La suite des opérations, les registres et les structures viennent du pilote de
// MediaTek pour Linux (mt7921/pci.c, mt7921/pci_mcu.c, mt7921/init.c, mt7921/main.c,
// mt7921/mcu.c, mt7921/mac.c, mt792x_dma.c, mt792x_core.c, mt792x_mac.c,
// mt76_connac_mcu.c, dma.c) : voir la mention dans mt7902_hardware.h.
//
// QEMU n'imite pas cette carte. Chaque étape affiche donc ce qu'elle a lu : en cas
// d'échec sur un vrai PC, une photo de l'écran dit où on s'est arrêté.
#include "drivers/wifi/mt7902.h"
#include "arch/x86_64/cpu.h"
#include "drivers/clock.h"
#include "drivers/fw_cfg.h"
#include "drivers/pci.h"
#include "drivers/wifi/firmware_file.h"
#include "drivers/wifi/mt7902_firmware.h"
#include "drivers/wifi/mt7902_hardware.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "net/net.h"
#include "net/wifi.h"
#include "sched/scheduler.h"

#define VECTOR_WIFI     (VECTOR_IRQ + 29)       // après celui de la carte Intel
#define RESPONSE_WAIT_MS 3000                   // comme Linux
#define SEND_WAIT_MS    1000
#define SCAN_WAIT_MS    20000                   // une recherche prend quelques secondes
#define PRINT_NETWORKS  12                      // les plus forts ; l'écran n'est pas infini
#define MESSAGE_MAX     8192                    // un message peut tenir sur plusieurs tampons
#define CHUNK_SIZE      4096                    // un paquet de firmware
#define MAX_BLOCKS      16
#define MAX_NOTED       6
#define OWN_TRIES       10
#define START_TRIES     2                       // Linux recommence jusqu'à dix fois
#define LOG_LINES       2                       // du journal du firmware, les dernières
#define LOG_WIDTH       96
#define FRAME_SLOTS     64                      // tampons d'émission
#define SLOT_RECLAIM_MS  2000                   // sans nouvelle de la carte, on le reprend
#define FRAME_SLOT_SIZE 2048
#define FRAME_AT        64                      // la trame, après descripteur et adresses
#define CHANNEL_MS      1000                    // durée demandée sur un canal, comme Linux
#define REPLY_MS        300                     // attente d'une réponse de la borne
#define REPLY_TRIES     3
#define KEY_WAIT_MS     1500                    // attente du premier message de clé

#define PCI_VENDOR_MEDIATEK 0x14C3
#define PCI_DEVICE_MT7902   0x7902
#define PCI_REG_REVISION    0x08
#define PCI_REG_SUBSYSTEM   0x2C

struct ring {
    volatile struct ring_slot *slots;
    uint32_t registers;             // position de ses quatre registres dans la fenêtre
    uint32_t count;
    uint32_t head;                  // prochaine case à remplir
    uint32_t tail;                  // réception : prochaine case à lire
    uint8_t *buffers;               // réception : un tampon par case ; émission : un seul

    // Réception : le message en cours, recollé s'il arrive en plusieurs tampons
    uint8_t *message;
    uint32_t message_size;
    int complete;                   // il est entier : le prochain repartira de zéro
};

struct card {
    // Ce qui reste d'un essai de démarrage au suivant (voir forget)
    struct pci_device pci;
    volatile uint8_t *window;
    struct spinlock lock;           // l'interruption réveille le thread qui attend
    struct thread_queue waiting;
    int interrupt, interrupt_set;
    // Un seul thread à la fois parle à la carte : celui d'un programme (chercher,
    // s'associer), celui du réseau (émettre), ou le nôtre (listener)
    struct mutex busy;
    struct net_device net;          // « wlan0 », pour le reste du noyau
    int slow;                       // les données au débit le plus lent

    // Tout le reste repart de zéro à chaque essai
    uint32_t chip, revision;
    int started;                    // on a commencé à charger : recommencer a un sens

    // La mémoire partagée avec la carte, à rendre si le démarrage échoue
    struct {
        uint64_t address, pages;
    } blocks[MAX_BLOCKS];
    int block_count;

    struct ring tx_data, tx_command, tx_firmware, rx_event, rx_data;
    int dma_on;

    uint8_t sequence;               // numéro de la dernière commande
    uint16_t unanswered;            // un bit par numéro dont on n'attend pas la réponse
    uint8_t uni_cid;                // la commande « UNI » dont on attend la réponse, ou 0
    int commands;                   // combien on en a envoyé

    // Ce que la carte a dit d'elle
    uint8_t mac[6];
    int antennas, has_6ghz;

    // Depuis que le firmware tourne, on vérifie qu'il nous écoute toujours (voir watch)
    int running;
    uint64_t ready_us;              // l'heure où il a dit être prêt
    uint64_t well_us;               // la dernière fois que tout allait bien, et à quelle commande
    int well_command;
    uint32_t mcu_pending;           // ce qu'il nous a signalé et qu'on n'a pas encore traité
    const char *wait_problem;       // ce que watch a trouvé pendant une attente
    int incidents, printed, silent; // anneaux coupés ; déjà affichés ; sans rien demander
    struct {
        const char *step;
        int command, waiting;
        uint64_t at_us, well_us;
        int well_command;
        uint32_t config, mcu, causes, flag, owner, state, command_card, event_card;
    } first;                        // le premier incident
    int repairs, restarted;         // les réparations demandées par le firmware (voir recover)
    struct {
        uint32_t answer;
        int reset_ms, recovered_ms, normal_ms;
    } repair;                       // la dernière

    // Les dernières lignes du journal du firmware
    char log[LOG_LINES][LOG_WIDTH];
    int logs;

    // La recherche des réseaux
    uint8_t scan_sequence;
    int scan_done;
    uint32_t frames, announcements, others;

    int signal, interrupts;

    // Les trames à émettre : FRAME_SLOTS tampons. Le numéro du tampon sert de
    // jeton : la carte le rend quand elle a fini d'émettre la trame.
    uint8_t *tx_frames;
    uint32_t tx_next;
    uint64_t tx_since[FRAME_SLOTS]; // depuis quand la carte l'a ; 0 : il est libre

    // L'association à une borne (voir join)
    struct {
        int active;                 // on regarde ce que la borne nous envoie
        int joined;
        uint8_t bssid[6];
        int band;
        uint8_t token;              // numéro de la demande de canal
        int granted, grant_status, grant_channel, grant_ms;
        int channel_held;           // le canal demandé n'a pas encore été rendu
        int auth_seen, assoc_seen, left, key_seen;
        int keyed;                  // la carte a la clé de nos trames : le réseau passe
        int key_protected;          // le dernier message de clé est arrivé chiffré
        uint16_t auth_code, assoc_code, number, left_code;
        uint32_t sent, reports, errors, freed;  // émissions, comptes rendus, jetons rendus
        uint32_t heard, from_ap, kinds, key_messages;
        uint32_t decrypted, unreadable; // trames chiffrées de la borne : lues ou non
        // Les données : trames Ethernet émises, reçues, perdues faute de tampon ;
        // tampons repris sans nouvelle de la carte
        uint32_t data_sent, data_received, dropped, reclaimed;
    } join;

    // Ce qui s'est passé, pour l'afficher
    const char *step;               // ce qu'on était en train de faire
    uint32_t causes_seen, mcu_seen;
    int events, chunks, last_status, stuck;
    struct {
        uint8_t type, eid, sequence;
        uint32_t size;
    } noted[MAX_NOTED];             // les messages que personne n'attendait
    int noted_count;
};

// Oublie tout d'un essai de démarrage, sauf où est la carte
static void forget(struct card *c)
{
    size_t kept = __builtin_offsetof(struct card, chip);
    memset((uint8_t *)c + kept, 0, sizeof(*c) - kept);
}

static struct card card;            // une seule carte Wi-Fi par PC
static int card_found;

// ── Les registres ──
// Les zones de la puce câblées dans la fenêtre (voir mt7902_hardware.h). Linux en
// connaît une quarantaine (mt7921/pci.c) : seules celles dont on se sert sont ici.
static const struct window_zone {
    uint32_t chip, window, size;
} zones[] = {
    { 0x00410000, 0x90000, 0x10000 },   // la mémoire du processeur de la carte
    { 0x54000000, 0x02000, 0x01000 },   // WFDMA, vu du côté de la carte
    { 0x55000000, 0x03000, 0x01000 },   // un second, que cette carte n'a peut-être pas
    { 0x7C020000, 0xD0000, 0x10000 },   // CONN_INFRA : WFDMA et son ordonnanceur
    { 0x7C060000, 0xE0000, 0x10000 },   // CONN_INFRA : qui tient la carte, son état
    // Le MAC, pour la bande 0 puis la bande 1 (voir mac_setup)
    { 0x820CD000, 0x0F000, 0x01000 },   // MDP : le tri des trames reçues
    { 0x820D0000, 0x30000, 0x10000 },   // WTBLON : la table des correspondants
    { 0x820E4000, 0x21000, 0x00400 },   // TMAC : l'émission
    { 0x820E5000, 0x21400, 0x00800 },   // RMAC : la réception
    { 0x820E7000, 0x21E00, 0x00200 },   // DMA
    { 0x820E9000, 0x23400, 0x00200 },   // WTBLOFF
    { 0x820ED000, 0x24800, 0x00800 },   // MIB : les compteurs
    { 0x820F4000, 0xA1000, 0x00400 },
    { 0x820F5000, 0xA1400, 0x00800 },
    { 0x820F7000, 0xA1E00, 0x00200 },
    { 0x820F9000, 0xA3400, 0x00200 },
    { 0x820FD000, 0xA4800, 0x00800 },
};

static uint32_t window_read(struct card *c, uint32_t at)
{
    return *(volatile uint32_t *)(c->window + at);
}

static void window_write(struct card *c, uint32_t at, uint32_t v)
{
    *(volatile uint32_t *)(c->window + at) = v;
}

// La position dans la fenêtre d'une adresse de la puce. Peut déplacer la fenêtre
// mobile : à n'appeler que depuis le thread du pilote, jamais dans l'interruption.
static uint32_t locate(struct card *c, uint32_t address)
{
    if (address < WINDOW_SIZE)
        return address;
    for (unsigned i = 0; i < sizeof(zones) / sizeof(zones[0]); i++)
        if (address >= zones[i].chip && address - zones[i].chip < zones[i].size)
            return zones[i].window + (address - zones[i].chip);
    uint32_t remap = window_read(c, REMAP_L1);
    window_write(c, REMAP_L1, (remap & ~REMAP_L1_BASE_MASK) | address >> 16);
    window_read(c, REMAP_L1);           // relire pousse l'écriture jusqu'à la carte
    return REMAP_L1_WINDOW + (address & 0xFFFF);
}

static uint32_t read32(struct card *c, uint32_t address)
{
    return window_read(c, locate(c, address));
}

static void write32(struct card *c, uint32_t address, uint32_t v)
{
    window_write(c, locate(c, address), v);
}

static void set_bits(struct card *c, uint32_t address, uint32_t bits)
{
    uint32_t at = locate(c, address);
    window_write(c, at, window_read(c, at) | bits);
}

static void clear_bits(struct card *c, uint32_t address, uint32_t bits)
{
    uint32_t at = locate(c, address);
    window_write(c, at, window_read(c, at) & ~bits);
}

// Remplace les bits `mask` du registre par `bits`
static void change_bits(struct card *c, uint32_t address, uint32_t mask, uint32_t bits)
{
    uint32_t at = locate(c, address);
    window_write(c, at, (window_read(c, at) & ~mask) | bits);
}

static uint64_t now_ms(void)
{
    return clock_us() / 1000;
}

// Attend que les bits `mask` du registre valent `bits`, en regardant toutes les
// millisecondes. Renvoie 0 si ce n'est pas arrivé en `ms` millisecondes.
static int wait_bits(struct card *c, uint32_t address, uint32_t mask, uint32_t bits, uint64_t ms)
{
    uint64_t end = clock_us() + ms * 1000;
    for (;;) {
        if ((read32(c, address) & mask) == bits)
            return 1;
        if (clock_us() >= end)
            return 0;
        thread_sleep_ms(1);
    }
}

// ── La mémoire partagée ──
// `count` pages à la suite, remplies de zéros, ou 0. La carte ne connaît que des
// adresses sur 32 bits : au-dessus de 4 Go, on refuse.
static void *shared_pages(struct card *c, uint64_t count)
{
    if (c->block_count == MAX_BLOCKS)
        return 0;
    uint64_t address = pmm_alloc(count);
    if (!address)
        return 0;
    if (address + count * PAGE_SIZE > 1ull << 32) {
        pmm_free(address, count);
        return 0;
    }
    c->blocks[c->block_count].address = address;
    c->blocks[c->block_count++].pages = count;
    memset(phys_to_virt(address), 0, count * PAGE_SIZE);
    return phys_to_virt(address);
}

static void free_shared(struct card *c)
{
    for (int i = 0; i < c->block_count; i++)
        pmm_free(c->blocks[i].address, c->blocks[i].pages);
    c->block_count = 0;
}

static uint64_t pages_for(uint64_t bytes)
{
    return (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
}

// ── Prendre la carte, la remettre à zéro ──
// La carte est soit au firmware, soit au pilote. Linux la rend d'abord, puis la
// prend : elle repart ainsi d'un état connu, quoi qu'ait fait le BIOS avant nous.
static int give_to_firmware(struct card *c)
{
    for (int i = 0; i < OWN_TRIES; i++) {
        write32(c, CONN_ON_LPCTL, LPCTL_SET_OWN);
        if (wait_bits(c, CONN_ON_LPCTL, LPCTL_OWN_SYNC, LPCTL_OWN_SYNC, 50))
            return 1;
    }
    return 0;
}

static int take(struct card *c)
{
    for (int i = 0; i < OWN_TRIES; i++) {
        write32(c, CONN_ON_LPCTL, LPCTL_CLR_OWN);
        thread_sleep_ms(3);             // le temps que le lien PCI Express se réveille
        if (wait_bits(c, CONN_ON_LPCTL, LPCTL_OWN_SYNC, 0, 50))
            return 1;
    }
    return 0;
}

// Remet à zéro toute la partie Wi-Fi : son processeur repart dans son programme en
// ROM, et attend qu'on lui charge un firmware
static int reset_wifi(struct card *c)
{
    clear_bits(c, WFSYS_SW_RST, WFSYS_SW_RST_B);
    thread_sleep_ms(50);
    set_bits(c, WFSYS_SW_RST, WFSYS_SW_RST_B);
    return wait_bits(c, WFSYS_SW_RST, WFSYS_SW_INIT_DONE, WFSYS_SW_INIT_DONE, 500);
}

// ── Les interruptions ──
// On ne fait rien d'autre ici que fermer les causes et réveiller le thread : c'est
// lui qui regarde ce qui est arrivé, puis les rouvre (voir service).
static void on_interrupt(struct interrupt_frame *f)
{
    (void)f;
    struct card *c = &card;
    window_write(c, HOST_INT_ENA, 0);
    uint64_t flags = spin_lock(&c->lock);
    c->signal = 1;
    c->interrupts++;
    wake_all(&c->waiting);
    spin_unlock(&c->lock, flags);
}

#define INT_USED (INT_RX_DONE_EVENT | INT_RX_DONE_DATA | INT_MCU_CMD)

// Lit et efface ce que le firmware nous signale. Renvoie tout ce qu'il a signalé
// et qu'on n'a pas encore traité.
static uint32_t read_mcu(struct card *c)
{
    uint32_t mcu = window_read(c, MCU_CMD);
    if (mcu && mcu != 0xFFFFFFFF) {
        window_write(c, MCU_CMD, mcu);
        c->mcu_seen |= mcu;
        c->mcu_pending |= mcu;
    }
    return c->mcu_pending;
}

// Efface les causes signalées, qu'une interruption soit arrivée ou non
static void acknowledge(struct card *c)
{
    uint32_t causes = window_read(c, HOST_INT_STA);
    if (causes == 0xFFFFFFFF)           // la carte ne répond plus
        return;
    window_write(c, HOST_INT_STA, causes);
    c->causes_seen |= causes;
    if (causes & INT_MCU_CMD)
        read_mcu(c);
}

// ── Les anneaux ──
static uint32_t ring_read(struct card *c, struct ring *r, uint32_t which)
{
    return window_read(c, r->registers + which);
}

static void ring_write(struct card *c, struct ring *r, uint32_t which, uint32_t v)
{
    window_write(c, r->registers + which, v);
}

// Donne à la carte le tampon vide de la case `head`, et passe à la suivante
static void rx_give(struct ring *r)
{
    volatile struct ring_slot *slot = &r->slots[r->head];
    slot->buffer = (uint32_t)virt_to_phys(r->buffers + (uint64_t)r->head * RX_BUFFER_SIZE);
    slot->buffer1 = 0;
    slot->control = SLOT_LENGTH(RX_BUFFER_SIZE);    // sans SLOT_DONE : elle est à la carte
    slot->info = 0;
    r->head = (r->head + 1) % r->count;
}

// Met l'anneau en service : toutes ses cases sont libres, et la carte repart de la
// première
static void ring_start(struct card *c, struct ring *r, int receive)
{
    // Une case « traitée » est une case libre : la carte n'y touchera pas
    for (uint32_t i = 0; i < r->count; i++)
        r->slots[i].control = SLOT_DONE;

    ring_write(c, r, RING_CPU_INDEX, 0);
    ring_write(c, r, RING_DMA_INDEX, 0);
    ring_write(c, r, RING_COUNT, r->count);
    ring_write(c, r, RING_BASE, (uint32_t)virt_to_phys((void *)r->slots));
    uint32_t start = ring_read(c, r, RING_DMA_INDEX);
    r->head = r->tail = start < r->count ? start : 0;
    r->message_size = 0;
    r->complete = 0;

    if (receive) {
        // Toutes les cases sauf une : un anneau plein ressemblerait à un anneau vide
        for (uint32_t i = 0; i < r->count - 1; i++)
            rx_give(r);
        ring_write(c, r, RING_CPU_INDEX, r->head);
    }
}

// `buffer_pages` : la mémoire des tampons. Un anneau d'émission n'en a qu'un, où
// l'on recopie ce qu'on envoie ; celui des trames, dont on ne se sert pas encore,
// n'en a pas.
static int ring_create(struct card *c, struct ring *r, uint32_t registers, uint32_t count,
                       int receive, uint64_t buffer_pages)
{
    r->registers = registers;
    r->count = count;
    r->slots = shared_pages(c, pages_for(count * sizeof(struct ring_slot)));
    r->buffers = buffer_pages ? shared_pages(c, buffer_pages) : 0;
    if (!r->slots || (buffer_pages && !r->buffers))
        return 0;
    ring_start(c, r, receive);
    return 1;
}

// Arrête les échanges. Renvoie 0 si la carte est restée occupée.
static int dma_disable(struct card *c, int reset)
{
    clear_bits(c, GLO_CFG, GLO_TX_DMA_EN | GLO_RX_DMA_EN | GLO_DISP_BASE_PTR_CHAIN_EN
               | GLO_OMIT_TX_INFO | GLO_OMIT_RX_INFO | GLO_OMIT_RX_INFO_PFET2);
    c->dma_on = 0;
    if (!wait_bits(c, GLO_CFG, GLO_TX_DMA_BUSY | GLO_RX_DMA_BUSY, 0, 100))
        return 0;
    clear_bits(c, GLO_CFG_EXT0, EXT0_TX_DMASHDL_EN);
    set_bits(c, DMASHDL_SW_CONTROL, DMASHDL_BYPASS);
    if (reset) {
        clear_bits(c, WFDMA0_RST, RST_DMASHDL_ALL_RST | RST_LOGIC_RST);
        set_bits(c, WFDMA0_RST, RST_DMASHDL_ALL_RST | RST_LOGIC_RST);
    }
    return 1;
}

static const char *prepare_rings(struct card *c)
{
    // Les tailles sont celles de Linux. On ne se sert pas encore de l'anneau
    // d'émission des trames, mais la carte l'attend peut-être : on le règle comme lui.
    if (!ring_create(c, &c->tx_data, TX_RING(TXQ_DATA), TX_DATA_RING_SIZE, 0, 0))
        return "no memory below 4 GB for the transmit ring";
    write32(c, TX_RING_EXT_CTRL(0), 0x4);
    if (!ring_create(c, &c->tx_command, TX_RING(TXQ_COMMAND), TX_COMMAND_RING_SIZE, 0, 1)
        || !ring_create(c, &c->tx_firmware, TX_RING(TXQ_FIRMWARE), TX_FIRMWARE_RING_SIZE, 0, 1))
        return "no memory below 4 GB for the command rings";
    if (!ring_create(c, &c->rx_event, RX_RING(RXQ_EVENT), RX_EVENT_RING_SIZE, 1,
                     pages_for((uint64_t)RX_EVENT_RING_SIZE * RX_BUFFER_SIZE))
        || !ring_create(c, &c->rx_data, RX_RING(RXQ_DATA), RX_DATA_RING_SIZE, 1,
                        pages_for((uint64_t)RX_DATA_RING_SIZE * RX_BUFFER_SIZE)))
        return "no memory below 4 GB for the receive rings";
    c->rx_event.message = shared_pages(c, pages_for(MESSAGE_MAX));
    c->rx_data.message = shared_pages(c, pages_for(MESSAGE_MAX));
    if (!c->rx_event.message || !c->rx_data.message)
        return "out of memory for the messages";
    c->tx_frames = shared_pages(c, pages_for(FRAME_SLOTS * FRAME_SLOT_SIZE));
    if (!c->tx_frames)
        return "no memory below 4 GB for the frames to send";
    return 0;
}

static void dma_enable(struct card *c)
{
    // La part de mémoire interne de chaque anneau : les valeurs de Linux pour la MT7902
    for (int i = 0; i < 4; i++)
        write32(c, RX_RING_EXT_CTRL(i), PREFETCH(0x0040 * i, 0x4));
    for (int i = 0; i < 7; i++)
        write32(c, TX_RING_EXT_CTRL(i), PREFETCH(0x0100 + 0x0040 * i, 0x4));
    write32(c, TX_RING_EXT_CTRL(15), PREFETCH(0x02C0, 0x4));
    write32(c, TX_RING_EXT_CTRL(16), PREFETCH(0x0300, 0x4));

    write32(c, RST_DTX_PTR, ~0u);       // les anneaux d'émission repartent de la case 0
    c->tx_data.head = c->tx_command.head = c->tx_firmware.head = 0;
    write32(c, PRI_DLY_INT_CFG0, 0);
    set_bits(c, GLO_CFG, GLO_TX_WB_DDONE | GLO_FIFO_LITTLE_ENDIAN | GLO_CLK_GAT_DIS
             | GLO_OMIT_TX_INFO | GLO_DMA_SIZE(3) | GLO_FIFO_DIS_CHECK | GLO_RX_WB_DDONE
             | GLO_DISP_BASE_PTR_CHAIN_EN | GLO_OMIT_RX_INFO_PFET2);
    set_bits(c, GLO_CFG, GLO_TX_DMA_EN | GLO_RX_DMA_EN);
    c->dma_on = 1;
    set_bits(c, WFDMA_DUMMY_CR, WFDMA_NEED_REINIT);
    window_write(c, HOST_INT_ENA, INT_USED);
    set_bits(c, MCU2HOST_SW_INT_ENA, MCU_CMD_WAKE_RX_PCIE);
}

// ── Vérifier que la carte écoute toujours ──
// Aux deux premiers essais de la recherche des réseaux, le firmware a coupé lui-même
// les échanges par les anneaux (les deux bits « en service » de GLO_CFG) juste après
// avoir dit qui il était, et levé dans MCU_CMD le bit « arrête les anneaux ». C'est
// le début d'une réparation : il a vu une erreur chez lui, il se remet à zéro, et
// il attend que le pilote le suive pas à pas. Sans cela il ne répond plus à rien.
//
// Pourquoi il la lance, on ne le sait pas encore. watch() est donc appelée avant
// chaque commande et à chaque tour d'attente : elle note quand les anneaux ont été
// coupés et ce qu'on faisait, puis fait la réparation avec lui (recover). Linux ne
// fait pas cette réparation pour cette famille de cartes : il remet tout à zéro et
// recharge le firmware, ce que fait aussi mt7902_init si la réparation échoue.

// Remet les anneaux à zéro et les échanges en service
static const char *restart_dma(struct card *c)
{
    window_write(c, HOST_INT_ENA, 0);
    write32(c, PCIE_MAC_INT_ENABLE, 0);
    if (!dma_disable(c, 0))
        return "the card stays busy while its rings are restarted";
    ring_start(c, &c->tx_data, 0);
    ring_start(c, &c->tx_command, 0);
    ring_start(c, &c->tx_firmware, 0);
    ring_start(c, &c->rx_event, 1);
    ring_start(c, &c->rx_data, 1);
    dma_enable(c);
    write32(c, PCIE_MAC_INT_ENABLE, 0xFF);
    c->restarted++;
    return 0;
}

// Attend que le firmware signale `bit`. Renvoie le temps écoulé depuis `start_us`,
// en millisecondes, ou -1 s'il ne l'a pas fait en `ms` millisecondes.
static int wait_mcu(struct card *c, uint32_t bit, int ms, uint64_t start_us)
{
    for (int i = 0;; i++) {
        if (read_mcu(c) & bit) {
            c->mcu_pending &= ~bit;
            return (int)((clock_us() - start_us) / 1000);
        }
        if (i >= ms)
            return -1;
        thread_sleep_ms(1);
    }
}

// La réparation, dans l'ordre du pilote Linux des MT7915 (mt7915_mac_reset_work) :
//   nous : « mes anneaux sont arrêtés »      lui : « je me suis remis à zéro »
//   nous : « mes anneaux sont refaits »      lui : « j'ai fini »
//   nous : « j'ai fini aussi »               lui : « je travaille de nouveau »
static const char *recover(struct card *c)
{
    static const uint32_t answers[] = { HOST_EVENT, HOST_EVENT_OTHER };
    uint64_t start = clock_us();
    c->repairs++;
    c->repair.reset_ms = c->repair.recovered_ms = c->repair.normal_ms = -1;
    c->mcu_pending &= ~(MCU_CMD_STOP_DMA | MCU_CMD_RESET_DONE | MCU_CMD_RECOVERY_DONE
                        | MCU_CMD_NORMAL_STATE);

    window_write(c, HOST_INT_ENA, 0);
    dma_disable(c, 0);
    for (unsigned i = 0; i < 2 && c->repair.reset_ms < 0; i++) {
        c->repair.answer = answers[i];
        write32(c, answers[i], HOST_EVENT_DMA_STOPPED);
        c->repair.reset_ms = wait_mcu(c, MCU_CMD_RESET_DONE, 500, start);
    }
    if (c->repair.reset_ms < 0)
        return "the firmware asked to stop the rings, then stayed silent";

    const char *problem = restart_dma(c);
    if (problem)
        return problem;
    write32(c, c->repair.answer, HOST_EVENT_DMA_INIT);
    c->repair.recovered_ms = wait_mcu(c, MCU_CMD_RECOVERY_DONE, 1000, start);
    write32(c, c->repair.answer, HOST_EVENT_RESET_DONE);
    c->repair.normal_ms = wait_mcu(c, MCU_CMD_NORMAL_STATE, 1000, start);
    if (c->repair.normal_ms < 0)
        return "the firmware did not come back to work after its repair";
    return 0;
}

// Renvoie 0 si la carte écoute, au besoin après une réparation (c->incidents a
// alors augmenté : ce qu'on lui avait envoyé juste avant est perdu). `waiting` : on
// attend une réponse, sinon on s'apprête à envoyer une commande.
static const char *watch(struct card *c, int waiting)
{
    const uint32_t on = GLO_TX_DMA_EN | GLO_RX_DMA_EN;
    const uint32_t stop = MCU_CMD_STOP_DMA | MCU_CMD_STOP_DMA_RELOAD;
    uint32_t config = window_read(c, GLO_CFG);
    uint32_t mcu = read_mcu(c);
    uint64_t now = clock_us();
    if ((config & on) == on && !(mcu & stop)) {
        c->well_us = now;
        c->well_command = c->commands;
        return 0;
    }
    if (!c->incidents++) {              // le premier : on retient tout ce qu'on voit
        c->first.step = c->step;
        c->first.command = c->commands;
        c->first.waiting = waiting;
        c->first.at_us = now - c->ready_us;
        c->first.well_us = now - c->well_us;
        c->first.well_command = c->well_command;
        c->first.config = config;
        c->first.mcu = mcu;
        c->first.causes = c->causes_seen | window_read(c, HOST_INT_STA);
        c->first.flag = read32(c, WFDMA_DUMMY_CR);
        c->first.owner = read32(c, CONN_ON_LPCTL);
        c->first.state = read32(c, CONN_ON_MISC);
        c->first.command_card = ring_read(c, &c->tx_command, RING_DMA_INDEX);
        c->first.event_card = ring_read(c, &c->rx_event, RING_DMA_INDEX);
    }
    // Les anneaux coupés sans demande : elle arrive peut-être un instant après
    for (int i = 0; i < 20 && !(mcu & stop); i++) {
        thread_sleep_ms(1);
        mcu = read_mcu(c);
    }
    if (mcu & MCU_CMD_STOP_DMA_RELOAD)
        return "the firmware asks to be loaded again";
    if (mcu & MCU_CMD_STOP_DMA)
        return recover(c);

    // Aucune demande : la carte s'est peut-être endormie. Linux la reprend, puis
    // regarde un mot que le firmware efface quand il a perdu ses anneaux.
    c->silent++;
    if ((read32(c, CONN_ON_LPCTL) & LPCTL_OWN_SYNC) && !take(c))
        return "the card went to sleep and does not wake up";
    if (!(read32(c, WFDMA_DUMMY_CR) & WFDMA_NEED_REINIT))
        return restart_dma(c);
    set_bits(c, GLO_CFG, on);
    return 0;
}

// ── Émettre ──
// Envoie `size` octets par l'anneau `r` : un en-tête éventuel, puis des données.
// Renvoie 0 si la carte ne les a pas pris.
static int send(struct card *c, struct ring *r, const void *header, uint32_t header_size,
                const void *data, uint32_t size)
{
    if (header_size + size > PAGE_SIZE)
        return 0;
    if (header_size)
        memcpy(r->buffers, header, header_size);
    if (size)
        memcpy(r->buffers + header_size, data, size);

    volatile struct ring_slot *slot = &r->slots[r->head];
    slot->buffer = (uint32_t)virt_to_phys(r->buffers);
    slot->buffer1 = 0;
    slot->info = 0;
    slot->control = SLOT_LENGTH(header_size + size) | SLOT_LAST;
    r->head = (r->head + 1) % r->count;
    ring_write(c, r, RING_CPU_INDEX, r->head);

    // On n'a qu'un tampon : attendre que la carte l'ait lu avant de le réutiliser.
    // Elle le fait en quelques microsecondes, d'où une attente sans dormir d'abord.
    uint64_t start = clock_us();
    for (;;) {
        if (ring_read(c, r, RING_DMA_INDEX) == r->head)
            return 1;
        uint64_t waited = clock_us() - start;
        if (waited >= SEND_WAIT_MS * 1000)
            return 0;
        if (waited < 2000)
            cpu_pause();
        else
            thread_sleep_ms(1);
    }
}

// ── Recevoir ──
// Prend dans l'anneau `r` ce que la carte y a mis. Renvoie 1 dès qu'un message est
// complet dans r->message (r->message_size octets), 0 s'il n'y a plus rien pour
// l'instant.
static int receive(struct card *c, struct ring *r)
{
    if (r->complete) {                  // le précédent a été lu : on repart de zéro
        r->message_size = 0;
        r->complete = 0;
    }
    for (;;) {
        volatile struct ring_slot *slot = &r->slots[r->tail];
        uint32_t control = slot->control;
        if (!(control & SLOT_DONE))
            return 0;
        uint32_t length = SLOT_GET_LENGTH(control);
        if (length > RX_BUFFER_SIZE)
            length = RX_BUFFER_SIZE;
        if (length > MESSAGE_MAX - r->message_size)     // trop long : on coupe
            length = MESSAGE_MAX - r->message_size;
        memcpy(r->message + r->message_size, r->buffers + (uint64_t)r->tail * RX_BUFFER_SIZE,
               length);
        r->message_size += length;
        r->tail = (r->tail + 1) % r->count;
        // La case libre de l'anneau a avancé d'un cran : on rend un tampon vide
        rx_give(r);
        ring_write(c, r, RING_CPU_INDEX, r->head);
        if (control & SLOT_LAST) {
            r->complete = 1;
            return 1;
        }
    }
}

static uint32_t word(const uint8_t *m, uint32_t index)
{
    uint32_t v;
    memcpy(&v, m + index * 4, 4);
    return v;
}

static int same_mac(const uint8_t *a, const uint8_t *b)
{
    for (int i = 0; i < 6; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

// Une trame entendue pendant qu'on s'associe, ou après : la réponse de la borne,
// son renvoi, ou le premier message de l'échange des clés
static void on_join_frame(struct card *c, const uint8_t *f, uint32_t size, uint32_t rxd1)
{
    c->join.heard++;
    if (size < 24)
        return;
    uint8_t type = f[0] & 0x0C;         // 0 : gestion, 8 : données
    if (same_mac(f + 10, c->join.bssid)) {
        c->join.from_ap++;
        // Un bit par sorte de trame : 0 à 15 pour la gestion, 16 à 19 pour le reste
        c->join.kinds |= 1u << (type ? 16 + (type >> 2) : f[0] >> 4);
        // Une trame chiffrée (bit « protégée ») : la carte dit si elle a su la lire
        // avec les clés qu'on lui a données
        if (type == 0x08 && (f[1] & 0x40)) {
            if (RXD1_SEC_MODE(rxd1)
                && !(rxd1 & (RXD1_CIPHER_MISMATCH | RXD1_CIPHER_LENGTH | RXD1_ICV_ERROR)))
                c->join.decrypted++;
            else
                c->join.unreadable++;
        }
    }
    uint16_t code, number;
    switch (wifi_join_frame(f, size, c->mac, c->join.bssid, &code, &number)) {
    case WIFI_FRAME_AUTH:
        c->join.auth_code = code;
        c->join.auth_seen = 1;
        return;
    case WIFI_FRAME_ASSOC:
        c->join.assoc_code = code;
        c->join.number = number;
        c->join.assoc_seen = 1;
        return;
    case WIFI_FRAME_LEFT:
        c->join.left_code = code;
        c->join.left = 1;
        if (c->join.joined) {
            if (c->join.keyed)
                net_link_changed(&c->net, 0);
            wifi_left(code);
        }
        return;
    }
    if (type != 0x08)
        return;
    // Des données. Une trame chiffrée que la carte n'a pas su lire ne vaut rien.
    int protected = (f[1] & 0x40) != 0;
    if (protected && (!RXD1_SEC_MODE(rxd1)
                      || (rxd1 & (RXD1_CIPHER_MISMATCH | RXD1_CIPHER_LENGTH | RXD1_ICV_ERROR))))
        return;
    static uint8_t ethernet[MAX_FRAME + 4];
    uint32_t length = wifi_data_unwrap(ethernet, sizeof(ethernet), f, size, c->mac,
                                       c->join.bssid);
    if (length < ETHERNET_HEADER)
        return;
    // Un message de l'échange des clés (protocole 0x888E) : pour la commande wifi.
    // Il arrive en clair pendant le premier échange, chiffré ensuite.
    if (ethernet[12] == 0x88 && ethernet[13] == 0x8E) {
        if (!same_mac(ethernet, c->mac))
            return;
        c->join.key_messages++;
        c->join.key_seen = 1;
        c->join.key_protected = protected;
        wifi_key_frame(ethernet + ETHERNET_HEADER, length - ETHERNET_HEADER);
        return;
    }
    // Le reste monte dans le réseau, mais jamais en clair : n'importe qui pourrait
    // fabriquer une telle trame
    if (!protected || !c->join.keyed)
        return;
    c->join.data_received++;
    net_receive(&c->net, ethernet, (int)length);
}

// Une trame entendue par la radio. On passe le descripteur que la carte a posé
// devant (voir mt7902_hardware.h), et on donne la trame 802.11 à la liste des
// réseaux, avec le canal et la force du signal lus dans le descripteur.
static void on_frame(struct card *c, const uint8_t *m, uint32_t size)
{
    c->frames++;
    uint32_t rxd0 = word(m, 0);
    if (RXD0_LENGTH(rxd0) < size)
        size = RXD0_LENGTH(rxd0);
    if (size < 24)
        return;
    uint32_t rxd1 = word(m, 1), rxd2 = word(m, 2), rxd3 = word(m, 3);
    uint32_t at = 24;
    if (rxd1 & RXD1_GROUP_4)
        at += 16;
    if (rxd1 & RXD1_GROUP_1)
        at += 16;
    if (rxd1 & RXD1_GROUP_2)
        at += 8;
    int signal = -127;
    if (rxd1 & RXD1_GROUP_3) {
        uint32_t strength_at = at + 4;  // le second mot du groupe 3
        at += 8;
        if (rxd1 & RXD1_GROUP_5) {      // avec le groupe 5, la mesure est dedans
            strength_at = at + 24;
            at += 72;
        }
        // Un octet par antenne : on garde celle qui entend le mieux
        for (int i = 0; i < c->antennas && strength_at + 4 <= size; i++)
            if (RCPI_TO_DBM(m[strength_at + i]) > signal)
                signal = RCPI_TO_DBM(m[strength_at + i]);
    }
    at += 2 * RXD2_HDR_OFFSET(rxd2);
    if ((rxd2 & RXD2_HDR_TRANS) || at >= size)
        return;                         // des données déjà traduites en Ethernet : pas pour nous
    int channel = (int)RXD3_CHANNEL(rxd3), band = 2;
    if (channel > 180) {                // la carte numérote ainsi les canaux à 6 GHz
        band = 6;
        channel = (channel - 181) * 4 + 1;
    } else if (channel > 14) {
        band = 5;
    }
    if (c->join.active)
        on_join_frame(c, m + at, size - at, rxd1);
    if (wifi_scan_frame(m + at, size - at, band, channel, signal))
        c->announcements++;
}

// Une ligne du journal du firmware : on garde les dernières, pour les afficher si
// quelque chose se passe mal
static void keep_log(struct card *c, const uint8_t *m, uint32_t size)
{
    struct debug_message d;
    if (size < sizeof(d))
        return;
    memcpy(&d, m, sizeof(d));
    if (d.type != DEBUG_MESSAGE_LOG)
        return;
    uint32_t length = d.length, n = 0;
    if (length > size - sizeof(d))
        length = size - (uint32_t)sizeof(d);
    char *line = c->log[c->logs++ % LOG_LINES];
    for (uint32_t i = 0; i < length && n < LOG_WIDTH - 1; i++) {
        char letter = (char)m[sizeof(d) + i];
        if (letter < 32 || letter > 126)
            letter = ' ';
        if (letter == ' ' && (!n || line[n - 1] == ' '))
            continue;                   // une seule espace à la fois
        line[n++] = letter;
    }
    line[n] = 0;
}

// Ce que la carte nous donne, quel que soit l'anneau : une trame, ou un message de
// son firmware. Renvoie 1 si c'est la réponse à la commande numéro `sequence`.
static int dispatch(struct card *c, const uint8_t *m, uint32_t size, uint8_t sequence)
{
    if (size < 4)
        return 0;
    uint32_t rxd0 = word(m, 0);
    uint32_t type = RXD0_TYPE(rxd0);
    if (type == RXD0_TYPE_EVENT && RXD0_FLAG(rxd0) == 1)    // une trame déguisée en message
        type = RXD0_TYPE_FRAME_MCU;
    if (type == RXD0_TYPE_FRAME || type == RXD0_TYPE_FRAME_MCU) {
        on_frame(c, m, size);
        return 0;
    }
    if (type == RXD0_TYPE_TX_STATUS) {
        // Un compte rendu par trame émise, de 8 mots, après 2 mots d'en-tête
        for (uint32_t at = 2; (at + 8) * 4 <= size; at += 8) {
            c->join.reports++;
            c->join.errors |= TXS0_ERRORS(word(m, at));
        }
        return 0;
    }
    if (type == RXD0_TYPE_TX_FREE) {
        // La carte a fini avec des tampons d'émission : ils resservent
        uint32_t count = TX_FREE_COUNT(word(m, 0));
        for (uint32_t i = 0; i < count && (i + 3) * 4 <= size; i++) {
            uint32_t info = word(m, 2 + i);
            if (info & TX_FREE_PAIR) {
                count++;
                continue;
            }
            if (TX_FREE_TOKEN(info) < FRAME_SLOTS)
                c->tx_since[TX_FREE_TOKEN(info)] = 0;
            c->join.freed++;
        }
        return 0;
    }
    if (type != RXD0_TYPE_EVENT || size < sizeof(struct event_header)) {
        c->others++;
        return 0;
    }
    const struct event_header *e = (const struct event_header *)m;
    c->events++;
    // Le canal demandé est à nous. Ce message porte le même numéro (0x27) qu'une
    // ligne du journal du firmware : c'est le bit « non sollicité » qui les distingue.
    if ((e->option & UNI_OPTION_UNSOLICITED) && e->eid == UNI_EVENT_ROC
        && size >= sizeof(*e) + 4 + sizeof(struct roc_grant)) {
        struct roc_grant grant;
        memcpy(&grant, m + sizeof(*e) + 4, sizeof(grant));
        c->join.grant_status = grant.status;
        c->join.grant_channel = grant.primary_channel;
        c->join.granted = 1;
        return 0;
    }
    switch (e->eid) {                   // ceux-là ne répondent jamais à une commande
    case EVENT_SCAN_DONE:
        c->scan_done = 1;
        return 0;
    case EVENT_DBG_MSG:
        keep_log(c, m + sizeof(*e), size - (uint32_t)sizeof(*e));
        return 0;
    case EVENT_LP_INFO: case EVENT_TX_DONE: case EVENT_BSS_BEACON_LOSS:
    case EVENT_SCHED_SCAN_DONE: case EVENT_RSSI_NOTIFY:
    case EVENT_COREDUMP:
        break;
    default:
        if (sequence && e->sequence == sequence) {
            // Une réponse « UNI » doit aussi nommer notre commande, comme chez Linux
            if (!c->uni_cid || (size >= sizeof(*e) + sizeof(struct uni_result)
                                && m[sizeof(*e)] == c->uni_cid))
                return 1;
        } else if (e->sequence && (c->unanswered & 1u << e->sequence)) {
            c->unanswered &= (uint16_t)~(1u << e->sequence);
            return 0;                   // la réponse à une commande qu'on n'attendait pas
        }
    }
    if (c->noted_count < MAX_NOTED) {
        c->noted[c->noted_count].type = (uint8_t)type;
        c->noted[c->noted_count].eid = e->eid;
        c->noted[c->noted_count].sequence = e->sequence;
        c->noted[c->noted_count++].size = size;
    }
    return 0;
}

// Regarde ce que la carte a déposé dans les deux anneaux de réception. Renvoie 1
// si la réponse à la commande numéro `sequence` est dans c->rx_event.message.
static int service(struct card *c, uint8_t sequence)
{
    acknowledge(c);
    int found = 0;
    while (!found && receive(c, &c->rx_event))
        found = dispatch(c, c->rx_event.message, c->rx_event.message_size, sequence);
    while (receive(c, &c->rx_data))
        dispatch(c, c->rx_data.message, c->rx_data.message_size, 0);
    window_write(c, HOST_INT_ENA, INT_USED);            // l'interruption les avait fermées
    return found;
}

// Dort jusqu'à la prochaine interruption. Sans interruption, on revient voir la
// carte 2 ms plus tard.
static void doze(struct card *c)
{
    uint64_t flags = spin_lock(&c->lock);
    if (!c->signal)
        wait_on_ms(&c->waiting, &c->lock, 2);
    c->signal = 0;
    spin_unlock(&c->lock, flags);
}

// Attend la réponse à la commande numéro `sequence`. Les autres messages sont
// traités au passage. Renvoie 0 aussi si la carte a coupé ses anneaux entre-temps
// (c->incidents a augmenté) : la commande est perdue. c->wait_problem dit alors,
// ou même avec la réponse, ce que watch n'a pas pu réparer.
static int wait_response(struct card *c, uint8_t sequence)
{
    uint64_t start = now_ms();
    int incidents = c->incidents;
    c->wait_problem = 0;
    for (;;) {
        int found = service(c, sequence);
        if (c->running) {
            c->wait_problem = watch(c, 1);
            if (!found && (c->wait_problem || c->incidents != incidents))
                return 0;
        }
        if (found)
            return 1;
        if (now_ms() - start >= RESPONSE_WAIT_MS)
            return 0;
        doze(c);
    }
}

// ── Les commandes ──
// Les familles de commandes : voir mt7902_hardware.h
enum { KIND_LOAD, KIND_CE, KIND_EXT, KIND_UNI };

// Envoie la commande `id` de la famille `kind`, avec son contenu. Si `respond`,
// attend la réponse, qui reste dans c->rx_event.message. Renvoie 0, ou ce qui ne
// va pas.
static const char *command(struct card *c, int kind, uint8_t id, const void *payload,
                           uint32_t size, int respond)
{
    for (int again = 0;; again++) {
        // Les numéros vont de 1 à 15 : 0 veut dire « message que personne n'a demandé »
        uint8_t sequence = ++c->sequence & 0xF;
        if (!sequence)
            sequence = ++c->sequence & 0xF;

        union {
            struct command_header classic;
            struct uni_header uni;
        } h;
        uint32_t header_size;
        memset(&h, 0, sizeof(h));
        if (kind == KIND_UNI) {
            header_size = sizeof(h.uni);
            h.uni.length = (uint16_t)(header_size - sizeof(h.uni.txd) + size);
            h.uni.cid = id;
            h.uni.packet_type = COMMAND_PACKET_TYPE;
            h.uni.sequence = sequence;
            h.uni.option = UNI_OPTION_SET_ACK;
        } else {
            header_size = sizeof(h.classic);
            h.classic.length = (uint16_t)(header_size - sizeof(h.classic.txd) + size);
            h.classic.pq_id = COMMAND_PQ_ID;
            h.classic.cid = kind == KIND_EXT ? CID_EXT : id;
            h.classic.packet_type = COMMAND_PACKET_TYPE;
            h.classic.set_query = kind == KIND_LOAD ? SET_QUERY_NONE : SET_QUERY_SET;
            h.classic.sequence = sequence;
            h.classic.ext_cid = kind == KIND_EXT ? id : 0;
            h.classic.ext_cid_ack = kind == KIND_EXT;
        }
        // Le descripteur d'émission est au même endroit dans les deux en-têtes
        h.classic.txd[0] = TXD0_BYTES(header_size + size) | TXD0_FORMAT_COMMAND | TXD0_QUEUE_MCU;
        h.classic.txd[1] = TXD1_LONG_FORMAT | TXD1_HEADER_COMMAND;

        // Le firmware répond à certaines commandes même si on ne lui demande rien :
        // on retient le numéro, pour ne pas s'étonner de cette réponse
        if (respond)
            c->unanswered &= (uint16_t)~(1u << sequence);
        else
            c->unanswered |= (uint16_t)(1u << sequence);
        c->uni_cid = kind == KIND_UNI && respond ? id : 0;

        if (c->running) {
            const char *problem = watch(c, 0);
            if (problem)
                return problem;
        }
        c->commands++;
        if (!send(c, &c->tx_command, &h, header_size, payload, size))
            return "the card did not take the command";
        if (!respond)
            return 0;
        int incidents = c->incidents;
        int found = wait_response(c, sequence);
        if (c->wait_problem)
            return c->wait_problem;
        if (found)
            return 0;
        // Si la carte a coupé ses anneaux pendant l'attente, puis s'est réparée,
        // la commande est perdue : on la renvoie, une fois
        if (c->incidents == incidents || again)
            return "no answer to the command";
    }
}

// Une commande « UNI » : sa réponse dit si le firmware l'a acceptée
static const char *uni_command(struct card *c, uint8_t id, const void *payload, uint32_t size)
{
    const char *problem = command(c, KIND_UNI, id, payload, size, 1);
    if (problem)
        return problem;
    struct uni_result result;
    memcpy(&result, c->rx_event.message + sizeof(struct event_header), sizeof(result));
    c->last_status = (int)result.status;
    return result.status ? "the firmware refused the command" : 0;
}

// L'état rendu par une commande de chargement : un octet de la réponse
static int response_status(struct card *c)
{
    return c->rx_event.message_size > EVENT_STATUS_AT ? c->rx_event.message[EVENT_STATUS_AT] : -1;
}

// Prend (`get`) ou rend le droit de charger le correctif. Renvoie la réponse de la
// carte (PATCH_...), ou -1.
static int patch_semaphore(struct card *c, int get)
{
    uint32_t request = get ? PATCH_SEM_GET : PATCH_SEM_RELEASE;
    if (command(c, KIND_LOAD, CID_PATCH_SEM_CONTROL, &request, sizeof(request), 1))
        return -1;
    return response_status(c);
}

// Annonce une région, puis l'envoie par paquets
static const char *send_region(struct card *c, const struct mt7902_region *region)
{
    struct {
        uint32_t address, size, mode;
    } request = { region->address, region->size, region->mode };
    // Deux adresses désignent le correctif, et demandent une autre commande
    uint8_t cid = region->address == 0x200000 || region->address == 0x900000
                ? CID_PATCH_START : CID_TARGET_ADDRESS_LEN;
    const char *problem = command(c, KIND_LOAD, cid, &request, sizeof(request), 1);
    if (problem)
        return problem;
    c->last_status = response_status(c);

    // Les paquets partent sans en-tête, par leur propre anneau, et la carte n'y
    // répond pas : elle sait où les ranger depuis l'annonce
    for (uint32_t done = 0; done < region->size;) {
        uint32_t part = region->size - done < CHUNK_SIZE ? region->size - done : CHUNK_SIZE;
        if (!send(c, &c->tx_firmware, 0, 0, region->data + done, part))
            return "the card stopped taking the firmware";
        done += part;
        c->chunks++;
    }
    return 0;
}

static const char *load_patch(struct card *c, const struct mt7902_image *patch, int *already)
{
    *already = 0;
    c->step = "asking for the patch semaphore";
    int answer = patch_semaphore(c, 1);
    if (answer == PATCH_IS_DL) {        // resté dans la carte depuis un autre système
        *already = 1;
        return 0;
    }
    if (answer != PATCH_NOT_DL_SEM_SUCCESS) {
        c->last_status = answer;
        return "could not get the patch semaphore";
    }
    c->step = "sending the patch";
    const char *problem = 0;
    for (int i = 0; !problem && i < patch->count; i++)
        problem = send_region(c, &patch->regions[i]);
    if (!problem) {
        c->step = "finishing the patch";
        uint8_t request[4] = { 0 };     // 0 : ne pas vérifier la somme de contrôle
        problem = command(c, KIND_LOAD, CID_PATCH_FINISH, request, sizeof(request), 1);
        if (!problem && (c->last_status = response_status(c)) != 0)
            problem = "the card refused the patch";
    }
    // Rendre le droit même après un échec, comme Linux
    answer = patch_semaphore(c, 0);
    if (!problem && answer != PATCH_REL_SEM_SUCCESS) {
        c->step = "releasing the patch semaphore";
        c->last_status = answer;
        problem = "could not release the patch semaphore";
    }
    return problem;
}

static const char *load_ram(struct card *c, const struct mt7902_image *ram)
{
    c->step = "sending the firmware";
    for (int i = 0; i < ram->count; i++) {
        if (ram->regions[i].skip)
            continue;
        const char *problem = send_region(c, &ram->regions[i]);
        if (problem)
            return problem;
    }
    c->step = "starting the firmware";
    struct {
        uint32_t option, address;
    } request = { ram->start_override ? FW_START_OVERRIDE : 0, ram->start_address };
    return command(c, KIND_LOAD, CID_FW_START, &request, sizeof(request), 1);
}

// « Qui es-tu ? » : la première commande pour le vrai firmware. La réponse est un
// compteur suivi de boîtes étiquetées ; on y prend l'adresse MAC et le nombre
// d'antennes.
static const char *ask_capability(struct card *c, int *elements)
{
    c->step = "asking the firmware who it is";
    const char *problem = command(c, KIND_CE, CID_GET_NIC_CAPABILITY, 0, 0, 1);
    if (problem)
        return problem;
    const uint8_t *m = c->rx_event.message;
    uint32_t size = c->rx_event.message_size, at = sizeof(struct event_header);
    if (size < at + 4)
        return "capability answer too short";
    int count = m[at] | m[at + 1] << 8;
    *elements = count;
    at += 4;
    int mac_found = 0;
    c->antennas = 2;                    // la MT7902 en a deux ; la réponse le confirme
    for (int i = 0; i < count && size - at >= 8; i++) {
        uint32_t type = word(m + at, 0), length = word(m + at, 1);
        at += 8;
        if (length > size - at)
            break;
        if (type == NIC_CAP_MAC_ADDRESS && length >= 6) {
            memcpy(c->mac, m + at, 6);
            mac_found = 1;
        } else if (type == NIC_CAP_PHY && length >= 5 && m[at + 4] >= 1 && m[at + 4] <= 4) {
            c->antennas = m[at + 4];
        } else if (type == NIC_CAP_6G && length >= 1) {
            c->has_6ghz = m[at];
        }
        at += length;
    }
    return mac_found ? 0 : "no MAC address in the capability answer";
}

// Un réglage donné en toutes lettres. La carte ne répond pas à cette commande.
static const char *chip_config(struct card *c, const char *text)
{
    static struct chip_config config;       // 328 octets, presque tous à zéro
    memset(&config, 0, sizeof(config));
    for (unsigned i = 0; text[i] && i < sizeof(config.data) - 1; i++)
        config.data[i] = text[i];
    return command(c, KIND_CE, CE_CHIP_CONFIG, &config, sizeof(config), 0);
}

// ── Arrêter ──
// La carte ne doit plus toucher à notre mémoire avant qu'on la rende
static void stop(struct card *c)
{
    window_write(c, HOST_INT_ENA, 0);
    write32(c, PCIE_MAC_INT_ENABLE, 0);
    int quiet = dma_disable(c, 1);
    int reset = reset_wifi(c);
    if (quiet || reset)
        free_shared(c);
    else
        kprintf("  wifi: the card stays busy, its %d memory blocks are not freed\n",
                c->block_count);
}

// ── Ce qu'on affiche ──
// Le premier incident vu par watch, et la dernière réparation. Une seule fois.
static void print_log(struct card *c)
{
    int count = c->logs < LOG_LINES ? c->logs : LOG_LINES;
    for (int i = c->logs - count; i < c->logs; i++)
        kprintf("  wifi: firmware log %d: %s\n", i + 1, c->log[i % LOG_LINES]);
}

// Les lignes restent courtes : une photo de l'écran coupe vite le bord droit
static void print_incident(struct card *c)
{
    if (c->incidents <= c->printed)
        return;
    if (!c->printed) {
        kprintf("  wifi: INCIDENT at %lu us, command %d (%s): rings cut by the card\n",
                c->first.at_us, c->first.command,
                c->first.waiting ? "waiting for its answer" : "before sending it");
        kprintf("  wifi: during: %s; fine %lu us before\n", c->first.step, c->first.well_us);
        kprintf("  wifi: then: config %08x, MCU %08x, causes %08x, flag %08x, owner %x, state %x\n",
                c->first.config, c->first.mcu, c->first.causes, c->first.flag, c->first.owner,
                c->first.state);
    }
    c->printed = c->incidents;
    if (c->repairs)
        kprintf("  wifi: %d repairs via %08x: reset %d ms, recovered %d ms, back %d ms; card %u/%u\n",
                c->repairs, c->repair.answer, c->repair.reset_ms, c->repair.recovered_ms,
                c->repair.normal_ms, c->first.command_card, c->first.event_card);
    if (c->silent || c->incidents > 1)
        kprintf("  wifi: %d incidents in all, %d without a request, %d ring restarts\n",
                c->incidents, c->silent, c->restarted);
    print_log(c);                       // le firmware dit peut-être pourquoi
}

static void print_state(struct card *c)
{
    int printed = c->printed;
    print_incident(c);
    if (c->printed == printed)          // sinon print_incident vient de l'afficher
        print_log(c);
    kprintf("  wifi: stopped while %s, last status %d, command %d\n",
            c->step ? c->step : "starting", c->last_status, c->commands);
    kprintf("  wifi: state %08x, ownership %08x, DMA config %08x, flag %08x, causes seen %08x, "
            "MCU %08x\n", read32(c, CONN_ON_MISC), read32(c, CONN_ON_LPCTL), read32(c, GLO_CFG),
            read32(c, WFDMA_DUMMY_CR), c->causes_seen | window_read(c, HOST_INT_STA), c->mcu_seen);
    if (c->rx_event.registers)          // les anneaux ont été réglés
        kprintf("  wifi: rings (ours/card): command %u/%u, firmware %u/%u, event %u/%u, "
                "frame %u/%u\n",
                c->tx_command.head, ring_read(c, &c->tx_command, RING_DMA_INDEX),
                c->tx_firmware.head, ring_read(c, &c->tx_firmware, RING_DMA_INDEX),
                c->rx_event.tail, ring_read(c, &c->rx_event, RING_DMA_INDEX),
                c->rx_data.tail, ring_read(c, &c->rx_data, RING_DMA_INDEX));
    kprintf("  wifi: %d chunks sent, %d messages and %u frames received, %u others, "
            "%d CPU interrupts\n", c->chunks, c->events, c->frames, c->others, c->interrupts);
}

static void print_noted(struct card *c)
{
    for (int i = 0; i < c->noted_count; i++)
        kprintf("  wifi: unexpected message type %u id %02x (sequence %u), %u bytes\n",
                c->noted[i].type, c->noted[i].eid, c->noted[i].sequence, c->noted[i].size);
    c->noted_count = 0;
}

// ── Préparer la radio ──
// Les registres du MAC que Linux règle avant de s'en servir (mt7921_mac_init et
// mt792x_mac_init_band). La plupart ne comptent que pour émettre ou pour les
// statistiques ; on les règle tous comme lui, pour ne pas s'écarter d'un chemin
// qu'on sait bon. Renvoie le nombre de cases de la table restées occupées.
static int wtbl_clear(struct card *c, int index)
{
    change_bits(c, WTBL_UPDATE, WTBL_UPDATE_INDEX_MASK,
                (uint32_t)index | WTBL_UPDATE_ADM_COUNT_CLEAR);
    return wait_bits(c, WTBL_UPDATE, WTBL_UPDATE_BUSY, 0, 5);
}

static int mac_setup(struct card *c)
{
    // Une trame reçue ne dépasse pas 1536 octets ; la carte découpe elle-même les
    // trames groupées et donne aux trames de données un en-tête Ethernet
    change_bits(c, MDP_DCR1, MAX_RX_LEN_MASK, MAX_RX_LEN(1536));
    set_bits(c, MDP_DCR0, MDP_DCR0_DAMSDU_EN);
    set_bits(c, MDP_DCR0, MDP_DCR0_RX_HDR_TRANS_EN);

    int stuck = 0;
    for (int i = 0; i < WTBL_SIZE; i++)
        stuck += !wtbl_clear(c, i);
    for (int band = 0; band < 2; band++) {
        change_bits(c, TMAC_CTCR0(band), TMAC_CTCR0_REFTIME_MASK, 0x3F);
        set_bits(c, TMAC_CTCR0(band), TMAC_CTCR0_INS_DDLMT_VHT_SMPDU_EN | TMAC_CTCR0_INS_DDLMT_EN);
        set_bits(c, RMAC_MIB_TIME0(band), RMAC_MIB_RXTIME_EN);
        set_bits(c, RMAC_MIB_AIRTIME0(band), RMAC_MIB_RXTIME_EN);
        set_bits(c, MIB_SCR1(band), MIB_TXDUR_EN);
        set_bits(c, MIB_SCR1(band), MIB_RXDUR_EN);
        change_bits(c, DMA_DCR0(band), MAX_RX_LEN_MASK, MAX_RX_LEN(1536));
        clear_bits(c, DMA_DCR0(band), DMA_DCR0_RXD_G5_EN);     // pas de groupe 5 devant les trames
        change_bits(c, WTBLOFF_RSCR(band), WTBLOFF_RSCR_RCPI_MODE | WTBLOFF_RSCR_RCPI_PARAM(3),
                    WTBLOFF_RSCR_RCPI_PARAM(3));
    }
    return stuck;
}

// Les canaux que la radio a le droit d'utiliser. On ne sait pas dans quel pays on
// est : on donne la liste « monde » de Linux, la plus prudente. Sur les canaux 12
// et 13 et sur tous ceux à 5 GHz, la carte n'émet jamais la première (NO_IR). Pour
// une recherche où l'on ne fait qu'écouter, ça ne change rien.
static const char *set_channel_domain(struct card *c)
{
    static const uint8_t channels_5[] = {
        36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140,
        149, 153, 157, 161, 165,
    };
    enum { COUNT_2 = 13, COUNT_5 = sizeof(channels_5) };
    static struct __attribute__((packed)) {
        uint8_t alpha2[4];              // le pays ; « 00 » : inconnu
        uint8_t bw_2g, bw_5g, bw_6g, pad;   // les largeurs de canal permises
        uint8_t count_2g, count_5g, count_6g, pad2;
        struct __attribute__((packed)) {
            uint16_t channel, pad;
            uint32_t flags;
        } list[COUNT_2 + COUNT_5];
    } request;
    memset(&request, 0, sizeof(request));
    request.alpha2[0] = request.alpha2[1] = '0';
    request.bw_5g = request.bw_6g = 3;  // jusqu'à 160 MHz
    request.count_2g = COUNT_2;
    request.count_5g = COUNT_5;
    for (int i = 0; i < COUNT_2; i++) {
        request.list[i].channel = (uint16_t)(i + 1);
        request.list[i].flags = i + 1 >= 12 ? CHANNEL_NO_IR : 0;
    }
    for (int i = 0; i < COUNT_5; i++) {
        uint8_t channel = channels_5[i];
        request.list[COUNT_2 + i].channel = channel;
        request.list[COUNT_2 + i].flags = CHANNEL_NO_IR
                                        | (channel >= 52 && channel <= 144 ? CHANNEL_RADAR : 0);
    }
    return command(c, KIND_CE, CE_SET_CHAN_DOMAIN, &request, sizeof(request), 0);
}

// Tout ce que Linux envoie entre « le firmware tourne » et la première recherche
// (mt7921_init_hardware, __mt7921_start, mt7921_configure_filter,
// mt7921_add_interface). Renvoie 0, ou ce qui ne va pas ; c->step dit où.
static const char *prepare_radio(struct card *c)
{
    const char *problem;

    // Les deux premières commandes de Linux (mt7921_run_firmware) : à quelles
    // températures se brider, et « envoie-nous ton journal ». La carte n'y répond pas.
    c->step = "giving the firmware its first settings";
    problem = chip_config(c, "DowngradeTxStreamTemp 105 115");
    uint8_t log_on[4] = { 1 };
    if (!problem)
        problem = command(c, KIND_CE, CE_FWLOG_2_HOST, log_on, sizeof(log_on), 0);
    if (problem)
        return problem;

    // Les réglages d'usine de la radio sont dans la carte (« efuse ») : qu'il les lise
    c->step = "pointing the firmware at its radio calibration";
    struct __attribute__((packed)) {
        uint8_t mode, format;           // 0 : efuse ; 1 : en entier
        uint16_t length;
    } calibration = { 0, 1, 0 };
    problem = command(c, KIND_EXT, EXT_EFUSE_BUFFER_MODE, &calibration, sizeof(calibration), 1);
    if (problem)
        return problem;

    c->step = "setting the MAC registers";
    c->stuck = mac_setup(c);            // affiché plus tard : voir start_card
    struct __attribute__((packed)) {
        uint8_t index, band, reserved[2];
        uint32_t length_threshold, packet_threshold;
    } protect = { 1, 0, { 0 }, 0x92B, 2 };     // quand protéger une émission (RTS)
    problem = command(c, KIND_EXT, EXT_PROTECT_CTRL, &protect, sizeof(protect), 1);
    if (problem)
        return problem;

    // Linux interdit à cette carte de s'endormir, à la fin de son démarrage
    // (mt76_connac_mcu_set_deep_sleep)
    c->step = "telling the firmware to stay awake";
    problem = chip_config(c, "KeepFullPwr 1");
    if (problem)
        return problem;

    c->step = "switching the MAC on";
    uint8_t mac_on[4] = { 1, 0 };       // allumer, bande 0
    problem = command(c, KIND_EXT, EXT_MAC_INIT_CTRL, mac_on, sizeof(mac_on), 1);
    if (problem)
        return problem;

    c->step = "giving the list of channels";
    problem = set_channel_domain(c);
    if (problem)
        return problem;

    // Au repos : canal 1, 20 MHz de large, toutes les antennes
    c->step = "choosing the antennas";
    static struct __attribute__((packed)) {
        uint8_t control_channel, center_channel, bandwidth, tx_streams, rx_streams;
        uint8_t switch_reason, band_index, center_channel2;
        uint16_t cac_case;
        uint8_t channel_band, reserved0;
        uint32_t outband_frequency;
        uint8_t txpower_drop, ap_bandwidth, ap_center_channel, reserved1[57];
    } path;
    _Static_assert(sizeof(path) == 76, "mt7902: channel info");
    memset(&path, 0, sizeof(path));
    path.control_channel = path.center_channel = 1;
    path.tx_streams = (uint8_t)c->antennas;
    path.rx_streams = (uint8_t)((1u << c->antennas) - 1);  // un bit par antenne
    problem = command(c, KIND_EXT, EXT_SET_RX_PATH, &path, sizeof(path), 1);
    if (problem)
        return problem;

    c->step = "switching the radio on";
    uint8_t led[4] = { RADIO_LED_CTRL_ENABLE };
    problem = command(c, KIND_EXT, EXT_RADIO_ON_OFF_CTRL, led, sizeof(led), 0);
    led[0] = RADIO_ON_LED;
    if (!problem)
        problem = command(c, KIND_EXT, EXT_RADIO_ON_OFF_CTRL, led, sizeof(led), 0);
    if (problem)
        return problem;

    c->step = "setting the receive filter";
    static struct __attribute__((packed)) {
        uint8_t reserved[4];
        uint8_t mode, reserved2[3];
        uint32_t filter, bit_map;
        uint8_t bit_op, pad[51];
    } filter;
    _Static_assert(sizeof(filter) == 68, "mt7902: receive filter");
    memset(&filter, 0, sizeof(filter));
    filter.mode = 1;
    filter.filter = RX_FILTER_ENABLE;
    problem = command(c, KIND_CE, CE_SET_RX_FILTER, &filter, sizeof(filter), 0);
    if (problem)
        return problem;

    // Une « interface » : pour le firmware, c'est elle qui cherche les réseaux.
    // D'abord notre adresse MAC, puis l'interface elle-même, de type « station »
    // (un appareil qui se connecte à une borne).
    c->step = "declaring our MAC address";
    struct __attribute__((packed)) {
        uint8_t omac_index, band_index;
        uint16_t pad;
        uint16_t tag, length;           // une seule boîte : DEV_INFO_ACTIVE (0)
        uint8_t active, link_index, address[6];
    } device = { .length = 12, .active = 1 };
    memcpy(device.address, c->mac, 6);
    problem = uni_command(c, UNI_DEV_INFO_UPDATE, &device, sizeof(device));
    if (problem)
        return problem;

    c->step = "declaring the interface";
    struct __attribute__((packed)) {
        uint8_t bss_index, pad[3];
        uint16_t tag, length;           // une seule boîte : UNI_BSS_INFO_BASIC (0)
        uint8_t active, omac_index, hw_bss_index, band_index;
        uint32_t connection_type;
        uint8_t connection_state, wmm_index, bssid[6];
        uint16_t bmc_tx_wlan_index, beacon_interval;
        uint8_t dtim_period, phy_mode;
        uint16_t sta_index, nonht_basic_phy;
        uint8_t phy_mode_ext, link_index;
    } interface = {
        .length = 32, .active = 1,
        .connection_type = 0x10001,     // CONNECTION_INFRA_STA
        .connection_state = 1,
        .bmc_tx_wlan_index = WTBL_RESERVED, .sta_index = WTBL_RESERVED,
    };
    _Static_assert(sizeof(interface) == 36, "mt7902: interface");
    problem = uni_command(c, UNI_BSS_INFO_UPDATE, &interface, sizeof(interface));
    if (problem)
        return problem;
    wtbl_clear(c, WTBL_RESERVED);
    return 0;
}

// ── Chercher les réseaux ──
// On demande au firmware d'écouter tous les canaux permis, sans rien émettre
// (recherche « passive »). Les annonces arrivent pendant ce temps par dispatch ;
// le message EVENT_SCAN_DONE dit que c'est fini. `took_ms` : le temps passé.
static const char *scan(struct card *c, uint64_t *took_ms)
{
    static struct scan_request request;     // 1,2 Ko : trop gros pour la pile
    memset(&request, 0, sizeof(request));
    c->scan_sequence = (c->scan_sequence + 1) & 0x7F;
    request.sequence = c->scan_sequence;
    request.scan_type = SCAN_TYPE_PASSIVE;
    request.ssid_type = SCAN_SSID_WILDCARD;
    request.function = SCAN_FUNCTION_SPLIT;
    request.version = 1;
    memset(request.bssid, 0xFF, 6);         // toutes les bornes, pas une en particulier
    // channel_type 0 : tous les canaux ; les durées à 0 : au choix du firmware

    wifi_scan_start();
    int incidents = c->incidents;
    c->scan_done = 0;
    c->frames = c->announcements = 0;
    c->step = "asking for the scan";
    uint64_t start = now_ms();
    const char *problem = command(c, KIND_CE, CE_START_HW_SCAN, &request, sizeof(request), 0);
    c->step = "waiting for the end of the scan";
    while (!problem && !c->scan_done) {
        service(c, 0);
        if (c->scan_done)
            break;
        problem = watch(c, 1);
        if (!problem && c->incidents != incidents)
            problem = "the card switched its rings off during the scan";
        if (problem)
            break;
        if (now_ms() - start >= SCAN_WAIT_MS) {
            // L'arrêter, pour qu'elle ne continue pas dans notre dos
            uint8_t cancel[4] = { c->scan_sequence };
            command(c, KIND_CE, CE_CANCEL_HW_SCAN, cancel, sizeof(cancel), 0);
            problem = "the firmware never said the scan was over";
            break;
        }
        doze(c);
    }
    *took_ms = now_ms() - start;
    return problem;
}

// Éteint le MAC et ferme les interruptions : entre deux recherches, personne ne lit
// les trames que la carte entendrait
static void mac_off(struct card *c)
{
    uint8_t off[4] = { 0, 0 };
    c->step = "switching the MAC off";
    const char *problem = command(c, KIND_EXT, EXT_MAC_INIT_CTRL, off, sizeof(off), 1);
    if (problem)
        kprintf("  wifi: could not switch the MAC off: %s\n", problem);
    window_write(c, HOST_INT_ENA, 0);
}

// La radio est prête. On éteint le MAC : personne ne lit ce que la carte entendrait
// tant qu'un programme ne le demande pas. Chercher les réseaux et se connecter se
// font après le démarrage, par la commande wifi (wifi auto, lancée par init).
static void rest(struct card *c)
{
    print_noted(c);
    print_incident(c);
    mac_off(c);
    kprintf("  wifi: READY, %d antennas (wifi scan, then sudo wifi connect)\n", c->antennas);
}

// Une recherche demandée par un programme (commande wifi scan) : rallume le MAC,
// écoute, l'éteint. Rien ne s'affiche si tout va bien : l'écran est à
// l'utilisateur, c'est son programme qui montre la liste.
static const char *scan_again(void *card)
{
    struct card *c = card;
    uint64_t took_ms = 0;
    uint8_t mac_on[4] = { 1, 0 };
    mutex_lock(&c->busy);
    window_write(c, HOST_INT_ENA, INT_USED);
    c->step = "switching the MAC on";
    const char *problem = command(c, KIND_EXT, EXT_MAC_INIT_CTRL, mac_on, sizeof(mac_on), 1);
    if (!problem)
        problem = scan(c, &took_ms);
    // Pas une seule trame entendue : c'est arrivé à la première recherche après le
    // démarrage (23 décembre 2026), alors que la suivante entendait tout. On
    // recommence une fois.
    if (!problem && !c->frames)
        problem = scan(c, &took_ms);
    if (problem) {
        // Rare, et sans cela on ne saurait rien : tant pis pour l'écran
        kprintf("  wifi: scan failed while %s: %s\n", c->step, problem);
        print_state(c);
        window_write(c, HOST_INT_ENA, 0);
    } else {
        mac_off(c);
    }
    mutex_unlock(&c->busy);
    return problem;
}

// Lit un des deux fichiers. Renvoie 0, ou ce qui ne va pas, déjà affiché.
// ── S'associer à une borne ──
// L'ordre est celui de Linux (mac80211 et mt7921) :
//   1. décrire la borne au firmware (une « station » de plus dans sa table) ;
//   2. lui demander de rester sur le canal de la borne ;
//   3. s'authentifier, puis s'associer : deux questions, deux réponses ;
//   4. dire au firmware que le réseau est à nous (son adresse, son canal).
// Les clés viennent ensuite, par l'échange des quatre messages.

// Choisit un tampon d'émission libre. La carte rend chaque tampon quand elle a
// fini ; si elle n'en dit rien pendant deux secondes, on le reprend quand même.
// Renvoie -1 si tous sont pris.
static int take_slot(struct card *c)
{
    uint64_t now = now_ms() + 1;        // jamais 0, qui veut dire « libre »
    for (uint32_t i = 0; i < FRAME_SLOTS; i++) {
        uint32_t slot = (c->tx_next + i) % FRAME_SLOTS;
        uint64_t since = c->tx_since[slot];
        if (since && now - since < SLOT_RECLAIM_MS)
            continue;
        if (since)
            c->join.reclaimed++;
        c->tx_since[slot] = now;
        c->tx_next = slot + 1;
        return (int)slot;
    }
    return -1;
}

// Comment émettre une trame
#define SEND_FIXED_RATE 1               // au débit le plus lent, donc le plus sûr
#define SEND_PROTECT    2               // chiffrée par la carte

// Émet une trame vers la borne, par la file `queue` de la carte (QUEUE_...). La
// carte la répète elle-même jusqu'à quinze fois si la borne ne l'acquitte pas.
// Sans SEND_FIXED_RATE, elle choisit le débit d'après ce qui passe.
static const char *send_frame(struct card *c, const uint8_t *frame, uint32_t size, int queue,
                              int how)
{
    if (size < 24 || size > FRAME_SLOT_SIZE - FRAME_AT)
        return "frame too long to send";
    const char *problem = watch(c, 0);
    if (problem)
        return problem;
    int free_slot = take_slot(c);
    if (free_slot < 0) {                // la carte en a peut-être rendu sans qu'on l'ait lu
        service(c, 0);
        free_slot = take_slot(c);
    }
    if (free_slot < 0)
        return "no free transmit buffer";
    uint32_t token = (uint32_t)free_slot;
    uint8_t *memory = c->tx_frames + token * FRAME_SLOT_SIZE;
    uint32_t type = frame[0] >> 2 & 3, sub_type = frame[0] >> 4;
    uint32_t txd[8] = { 0 };
    txd[0] = TXD0_BYTES(size + sizeof(txd)) | TXD0_FORMAT_FRAME | TXD0_QUEUE(queue);
    txd[1] = TXD1_LONG_FORMAT | TXD1_WLAN_INDEX(WTBL_PEER) | TXD1_HEADER_80211
           | TXD1_HEADER_WORDS(24 / 2);
    txd[2] = TXD2_FRAME_TYPE(type) | TXD2_SUB_TYPE(sub_type);
    txd[3] = TXD3_REMAINING_TRIES(15);
    if (how & SEND_PROTECT)
        txd[3] |= TXD3_PROTECT_FRAME;
    txd[5] = TXD5_PID(FIRST_PID + c->join.sent % 100) | TXD5_STATUS_TO_HOST;
    if (how & SEND_FIXED_RATE) {
        txd[2] |= TXD2_FIX_RATE | TXD2_HTC_VALID;
        txd[3] |= TXD3_BA_DISABLE;
        txd[6] = TXD6_FIXED_BW | TXD6_RATE(c->join.band == 2 ? RATE_CCK_1 : RATE_OFDM_6);
    }
    txd[7] = TXD7_TYPE(type) | TXD7_SUB_TYPE(sub_type);
    struct frame_pointers pointers;
    memset(&pointers, 0, sizeof(pointers));
    pointers.msdu_id[0] = (uint16_t)(token | MSDU_ID_VALID);
    pointers.part[0].buffer0 = (uint32_t)virt_to_phys(memory + FRAME_AT);
    pointers.part[0].length0 = (uint16_t)(size | PART_LAST);
    memcpy(memory, txd, sizeof(txd));
    memcpy(memory + sizeof(txd), &pointers, sizeof(pointers));
    memcpy(memory + FRAME_AT, frame, size);

    struct ring *r = &c->tx_data;
    volatile struct ring_slot *slot = &r->slots[r->head];
    slot->buffer = (uint32_t)virt_to_phys(memory);
    slot->buffer1 = 0;
    slot->info = 0;
    slot->control = SLOT_LENGTH(FRAME_AT) | SLOT_LAST;
    r->head = (r->head + 1) % r->count;
    ring_write(c, r, RING_CPU_INDEX, r->head);
    c->join.sent++;
    // La carte lit les 64 octets en quelques microsecondes
    for (uint64_t start = clock_us(); ring_read(c, r, RING_DMA_INDEX) != r->head;) {
        if (clock_us() - start >= 100000)
            return "the card did not take the frame";
        cpu_pause();
    }
    return 0;
}

// Sert la carte jusqu'à ce que *flag soit vrai, pendant `ms` au plus. Renvoie ce qui
// ne va pas avec la carte ; si elle va bien, c'est *flag qui dit si c'est arrivé.
static const char *wait_flag(struct card *c, const int *flag, uint64_t ms)
{
    uint64_t start = now_ms();
    int incidents = c->incidents;
    for (;;) {
        service(c, 0);
        if (*flag || c->join.left)      // arrivé, ou la borne nous a renvoyés
            return 0;
        const char *problem = watch(c, 1);
        if (!problem && c->incidents != incidents)
            problem = "the card switched its rings off while joining";
        if (problem)
            return problem;
        if (now_ms() - start >= ms)
            return 0;
        doze(c);
    }
}

// Rend le canal demandé par stay_on_channel
static void release_channel(struct card *c)
{
    struct __attribute__((packed)) {
        uint8_t reserved[4];
        struct roc_abort abort;
    } request = { .abort = { .tag = 1, .length = sizeof(struct roc_abort),
                             .token = c->join.token, .dbdc_band = 0xFF } };
    command(c, KIND_UNI, UNI_ROC, &request, sizeof(request), 0);
    c->join.channel_held = 0;
}

// Demande au firmware de rester `ms` millisecondes sur le canal de la borne : sans
// cela, il n'émet rien. Sa réponse (« accordé ») arrive par dispatch.
static const char *stay_on_channel(struct card *c, const struct wifi_network *n, uint32_t ms)
{
    struct __attribute__((packed)) {
        uint8_t reserved[4];
        struct roc_acquire roc;
    } request = { .roc = {
        .length = sizeof(struct roc_acquire), .token = ++c->join.token,
        .control_channel = n->channel, .band = n->band == 2 ? 1 : 2,
        .center_channel = n->channel, .center_channel_from_ap = n->channel,
        .max_interval = ms, .dbdc_band = 0xFF,
    } };
    c->join.granted = 0;
    const char *problem = command(c, KIND_UNI, UNI_ROC, &request, sizeof(request), 0);
    if (problem)
        return problem;
    uint64_t start = now_ms();
    problem = wait_flag(c, &c->join.granted, 1000);
    c->join.grant_ms = (int)(now_ms() - start);
    c->join.channel_held = 1;
    if (!problem && !c->join.granted) {
        release_channel(c);
        problem = "the firmware did not give the channel";
    }
    return problem;
}

// Ajoute une boîte (tag, taille, contenu) à un message, et renvoie la nouvelle taille
static uint32_t add_box(uint8_t *m, uint32_t at, const void *box, uint32_t size)
{
    memcpy(m + at, box, size);
    return at + size;
}

// Les trois boîtes de la table des stations : à qui est la case, comment recevoir
// ses trames, et le sens des trames de données (vers la borne)
static uint32_t add_table_boxes(uint8_t *m, uint32_t at, int index, const uint8_t peer[6],
                                uint8_t muar_index, uint16_t aid, int fill)
{
    struct __attribute__((packed)) {
        uint16_t tag, length;
        struct wtbl_header header;
    } table = { .tag = STA_REC_WTBL, .length = sizeof(table),
                .header = { .wlan_index_low = (uint8_t)index, .operation = 1 } };
    struct wtbl_generic generic = { .tag = 0, .length = sizeof(generic),
                                    .muar_index = muar_index, .partial_aid = aid };
    struct wtbl_rx rx = { .tag = 1, .length = sizeof(rx), .rca1 = 1, .rca2 = 1, .rv = 1 };
    struct wtbl_translation translation = { .tag = 6, .length = sizeof(translation),
                                            .to_ds = 1, .no_rx_translation = 1 };
    memcpy(generic.peer, peer, 6);
    if (fill) {
        table.header.boxes = 3;
        table.length += sizeof(generic) + sizeof(rx) + sizeof(translation);
    }
    at = add_box(m, at, &table, sizeof(table));
    if (fill) {
        at = add_box(m, at, &generic, sizeof(generic));
        at = add_box(m, at, &rx, sizeof(rx));
        at = add_box(m, at, &translation, sizeof(translation));
    }
    return at;
}

// Décrit la borne au firmware, dans la case WTBL_PEER (mt7921_mcu_sta_update).
// `state` : STA_STATE_NONE avant de lui parler, STA_STATE_ASSOC une fois associé,
// avec notre numéro `aid`. `present` à 0 : l'oublier.
static const char *describe_peer(struct card *c, const struct wifi_network *n, int state,
                                 uint16_t aid, int present)
{
    uint8_t m[160];
    struct sta_header header = { .wlan_index_low = WTBL_PEER, .append = 1,
                                 .boxes = present ? 5 : 2 };
    struct sta_basic basic = {
        .tag = STA_REC_BASIC, .length = sizeof(basic), .connection_type = CONNECTION_INFRA_AP,
        .connection_state = present ? CONN_STATE_PORT_SECURE : CONN_STATE_DISCONNECT,
        .aid = aid, .extra = (uint16_t)(1 | (present && state != STA_STATE_ASSOC ? 2 : 0)),
    };
    memcpy(basic.peer, n->bssid, 6);
    uint32_t at = add_box(m, 0, &header, sizeof(header));
    at = add_box(m, at, &basic, sizeof(basic));
    if (present) {
        // Les débits simples seulement, ceux de la demande d'association
        // (wifi_assoc_request) : de 1 à 54 Mb/s en 2,4 GHz, de 6 à 54 en 5 GHz
        struct sta_phy phy = {
            .tag = STA_REC_PHY, .length = sizeof(phy),
            .basic_rates = n->band == 2 ? 0x000F : 0x0015,
            .phy_type = n->band == 2 ? 0x03 : 0x08,
            .rcpi = (uint8_t)(2 * (n->signal + 110)),
        };
        struct sta_rates rates = { .tag = STA_REC_RA, .length = sizeof(rates),
                                   .legacy = n->band == 2 ? 0x3FCF : 0x3FC0 };
        struct sta_state sta_state = { .tag = STA_REC_STATE, .length = sizeof(sta_state),
                                       .state = (uint8_t)state };
        at = add_box(m, at, &phy, sizeof(phy));
        at = add_box(m, at, &rates, sizeof(rates));
        at = add_box(m, at, &sta_state, sizeof(sta_state));
    }
    at = add_table_boxes(m, at, WTBL_PEER, n->bssid, 0, aid, present);
    return uni_command(c, UNI_STA_REC_UPDATE, m, at);
}

// Notre propre case (WTBL_RESERVED), une fois associé : c'est par elle que
// passent les trames que la borne envoie à tout le monde
static const char *describe_self(struct card *c, const struct wifi_network *n)
{
    uint8_t m[64];
    struct sta_header header = { .wlan_index_low = WTBL_RESERVED, .append = 1, .boxes = 1,
                                 .muar_index = 0xE };
    uint32_t at = add_box(m, 0, &header, sizeof(header));
    at = add_table_boxes(m, at, WTBL_RESERVED, n->bssid, 0xE, 0, 1);
    return uni_command(c, UNI_STA_REC_UPDATE, m, at);
}

// Dit au firmware à quel réseau on appartient (mt76_connac_mcu_uni_add_bss), ou,
// avec `n` à 0, qu'on n'appartient plus à aucun
static const char *declare_network(struct card *c, const struct wifi_network *n)
{
    struct __attribute__((packed)) {
        uint8_t bss_index, pad[3];
        struct bss_basic basic;
        struct bss_qos qos;
    } network = {
        .basic = { .tag = 0, .length = sizeof(struct bss_basic), .active = 1,
                   .connection_type = CONNECTION_INFRA_STA, .connection_state = !n,
                   .bmc_tx_wlan_index = WTBL_RESERVED, .sta_index = WTBL_RESERVED },
        .qos = { .tag = 15, .length = sizeof(struct bss_qos) },
    };
    if (!n)     // comme au démarrage (prepare_radio) : la seule première boîte
        return uni_command(c, UNI_BSS_INFO_UPDATE, &network, 4 + sizeof(struct bss_basic));
    memcpy(network.basic.bssid, n->bssid, 6);
    network.basic.beacon_interval = 100;        // la valeur de presque toutes les bornes
    network.basic.dtim_period = 1;
    network.basic.phy_mode = n->band == 2 ? 0x06 : 0x01;
    network.basic.nonht_basic_phy = n->band == 2 ? 0x03 : 0x08;
    const char *problem = uni_command(c, UNI_BSS_INFO_UPDATE, &network, sizeof(network));
    if (problem)
        return problem;
    // Son canal, large de 20 MHz
    struct __attribute__((packed)) {
        uint8_t bss_index, pad[3];
        struct bss_channel channel;
    } place = { .channel = {
        .tag = 2, .length = sizeof(struct bss_channel), .control_channel = n->channel,
        .center_channel = n->channel, .tx_streams = (uint8_t)c->antennas,
        .rx_streams = (uint8_t)((1u << c->antennas) - 1), .short_st = 1,
        .band = n->band == 2 ? 0 : 1,
    } };
    return uni_command(c, UNI_BSS_INFO_UPDATE, &place, sizeof(place));
}

// Envoie une demande et attend que la borne y réponde (*seen). La carte répète
// déjà chaque trame ; on redemande quand même, la réponse peut s'être perdue.
static const char *ask(struct card *c, const uint8_t *frame, uint32_t size, const int *seen)
{
    for (int try = 0; try < REPLY_TRIES && !*seen && !c->join.left; try++) {
        const char *problem = send_frame(c, frame, size, QUEUE_MANAGEMENT, SEND_FIXED_RATE);
        if (!problem)
            problem = wait_flag(c, seen, REPLY_MS);
        if (problem)
            return problem;
    }
    return 0;
}

static const char *join_steps(struct card *c, const struct wifi_network *n, const uint8_t *more,
                              uint32_t more_size)
{
    static uint8_t frame[WIFI_FRAME_MAX];
    c->step = "switching the MAC on";
    uint8_t mac_on[4] = { 1, 0 };
    const char *problem = command(c, KIND_EXT, EXT_MAC_INIT_CTRL, mac_on, sizeof(mac_on), 1);
    if (problem)
        return problem;
    c->step = "describing the access point to the firmware";
    wtbl_clear(c, WTBL_PEER);
    problem = describe_peer(c, n, STA_STATE_NONE, 0, 1);
    if (problem)
        return problem;

    c->step = "asking the firmware for the channel";
    problem = stay_on_channel(c, n, CHANNEL_MS);
    if (problem)
        return problem;
    c->step = "authenticating";
    problem = ask(c, frame, wifi_auth_request(frame, c->mac, n->bssid), &c->join.auth_seen);
    release_channel(c);
    if (problem)
        return problem;
    if (!c->join.auth_seen)
        return "the access point did not answer";
    if (c->join.auth_code)
        return wifi_refusal_text(c->join.auth_code);

    c->step = "asking the firmware for the channel again";
    problem = stay_on_channel(c, n, CHANNEL_MS);
    if (problem)
        return problem;
    c->step = "associating";
    uint32_t size = wifi_assoc_request(frame, c->mac, n, more, more_size);
    if (!size)
        return "association request too long";
    problem = ask(c, frame, size, &c->join.assoc_seen);
    if (problem)
        return problem;
    if (!c->join.assoc_seen)
        return c->join.left ? wifi_leave_text(c->join.left_code)
                            : "the access point did not answer";
    if (c->join.assoc_code)
        return wifi_refusal_text(c->join.assoc_code);

    c->step = "declaring the network to the firmware";
    problem = declare_network(c, n);
    if (!problem)
        problem = describe_peer(c, n, STA_STATE_ASSOC, c->join.number, 1);
    if (!problem)
        problem = describe_self(c, n);
    if (problem)
        return problem;
    // La borne commence aussitôt l'échange des clés : on attend son premier message,
    // pour que la commande wifi le trouve en revenant d'ici. Comme Linux, on garde
    // le canal demandé jusqu'à la fin de l'échange (voir set_keys).
    c->step = "waiting for the first key message";
    return wait_flag(c, &c->join.key_seen, KEY_WAIT_MS);
}

// De quoi comprendre, sur une photo, où l'association s'est arrêtée
static void print_join(struct card *c)
{
    kprintf("  wifi: join: channel granted %d (status %d) in %d ms, token %d\n",
            c->join.grant_channel, c->join.grant_status, c->join.grant_ms, c->join.token);
    kprintf("  wifi: join: %u frames sent, %u reports (errors %x), %u freed\n",
            c->join.sent, c->join.reports, c->join.errors, c->join.freed);
    kprintf("  wifi: join: heard %u frames, %u from it (kinds %05x), %u key messages\n",
            c->join.heard, c->join.from_ap, c->join.kinds, c->join.key_messages);
    kprintf("  wifi: join: auth %d code %d, assoc %d code %d, left %d code %d\n",
            c->join.auth_seen, c->join.auth_code, c->join.assoc_seen, c->join.assoc_code,
            c->join.left, c->join.left_code);
}

// Quitte la borne, ou nettoie après une association ratée, puis éteint le MAC.
// Sous c->busy.
static void leave_now(struct card *c)
{
    static uint8_t frame[WIFI_FRAME_MAX];
    struct wifi_network n;
    memset(&n, 0, sizeof(n));
    memcpy(n.bssid, c->join.bssid, 6);
    c->step = "leaving the access point";
    if (c->join.keyed && !c->join.left)
        net_link_changed(&c->net, 0);   // le réseau ne passe plus par ici
    c->join.keyed = 0;
    if (c->join.joined && !c->join.left)    // la politesse : lui dire qu'on s'en va
        send_frame(c, frame, wifi_leave_request(frame, c->mac, n.bssid), QUEUE_MANAGEMENT,
                   SEND_FIXED_RATE);
    c->join.joined = 0;
    if (c->join.channel_held)
        release_channel(c);
    describe_peer(c, &n, STA_STATE_NONE, 0, 0);
    declare_network(c, 0);
    c->join.active = 0;
    mac_off(c);
}

static void leave(void *card)
{
    struct card *c = card;
    mutex_lock(&c->busy);
    leave_now(c);
    mutex_unlock(&c->busy);
}

// S'associe à la borne `n`. `more` : les éléments à ajouter à la demande (la
// protection voulue). Renvoie 0 et notre numéro chez elle, ou ce qui ne va pas.
static const char *join(void *card, const struct wifi_network *n, const uint8_t *more,
                        uint32_t more_size, uint16_t *number)
{
    struct card *c = card;
    if (n->band == 6)
        return "6 GHz networks are not handled yet";
    mutex_lock(&c->busy);
    uint8_t token = c->join.token;
    memset(&c->join, 0, sizeof(c->join));
    memset(c->tx_since, 0, sizeof(c->tx_since));
    c->join.token = token;              // les numéros de demande ne se répètent pas
    memcpy(c->join.bssid, n->bssid, 6);
    c->join.band = n->band;
    c->join.active = 1;
    window_write(c, HOST_INT_ENA, INT_USED);
    const char *problem = join_steps(c, n, more, more_size);
    if (problem) {
        const char *step = c->step;
        kprintf("  wifi: join failed while %s: %s\n", step, problem);
        print_join(c);
        print_state(c);
        leave_now(c);
    } else {
        c->join.joined = 1;             // à partir d'ici, listener écoute la carte
        *number = c->join.number;
    }
    mutex_unlock(&c->busy);
    return problem;
}

// Écoute la carte tant qu'on est associé : c'est par ici qu'arrivent les trames
// de la borne, données et messages de clé. Un thread du noyau, lancé une fois.
static void listener(void *argument)
{
    struct card *c = argument;
    for (;;) {
        if (!c->join.joined || c->join.left) {
            thread_sleep_ms(50);
            continue;
        }
        mutex_lock(&c->busy);
        if (c->join.joined && !c->join.left) {
            service(c, 0);
            const char *problem = watch(c, 1);
            if (problem) {              // la carte ne suit plus : la connexion est perdue
                kprintf("wifi: connection lost: %s\n", problem);
                c->join.left = 1;
                if (c->join.keyed)
                    net_link_changed(&c->net, 0);
                wifi_left(WIFI_LEFT_CARD);
            }
        }
        mutex_unlock(&c->busy);
        doze(c);
    }
}

// ── L'échange des clés ──
// Il se fait dans la commande wifi (user/lib/wpa). Le pilote ne fait que porter
// les messages, puis ranger les clés dans la carte, qui chiffre ensuite elle-même.

// Envoie un message de clé à la borne : une trame de données comme les autres,
// avec le numéro de protocole 0x888E. En clair pendant le premier échange ; chiffrée
// ensuite, quand la borne nous a écrit chiffré.
static const char *send_key_message(void *card, const uint8_t *message, uint32_t size)
{
    struct card *c = card;
    static uint8_t ethernet[ETHERNET_HEADER + WIFI_KEY_MESSAGE_MAX];
    static uint8_t frame[WIFI_DATA_HEADER + WIFI_KEY_MESSAGE_MAX];
    if (size > WIFI_KEY_MESSAGE_MAX)
        return "key message too long";
    mutex_lock(&c->busy);
    memcpy(ethernet, c->join.bssid, 6);
    memcpy(ethernet + 6, c->mac, 6);
    ethernet[12] = 0x88;
    ethernet[13] = 0x8E;
    memcpy(ethernet + ETHERNET_HEADER, message, size);
    int protect = c->join.keyed && c->join.key_protected;
    uint32_t length = wifi_data_wrap(frame, ethernet, ETHERNET_HEADER + size, c->join.bssid,
                                     protect);
    c->step = "sending a key message";
    uint32_t reports = c->join.reports;
    const char *problem = send_frame(c, frame, length, QUEUE_DATA,
                                     SEND_FIXED_RATE | (protect ? SEND_PROTECT : 0));
    // Laisser à la carte le temps de l'émettre : le compte rendu d'émission le dit.
    // Sans cela, les clés pourraient arriver dans la carte avant le dernier message.
    for (uint64_t start = now_ms(); !problem && c->join.reports == reports
                                    && now_ms() - start < 200;) {
        service(c, 0);
        doze(c);
    }
    mutex_unlock(&c->busy);
    return problem;
}

// Range une clé dans la case `index` de la table des stations
// (mt76_connac_mcu_add_key)
static const char *set_key(struct card *c, int index, uint8_t muar_index, const uint8_t *key,
                           uint8_t key_index)
{
    struct __attribute__((packed)) {
        struct sta_header header;
        struct sta_key key;
    } m;
    memset(&m, 0, sizeof(m));
    m.header.wlan_index_low = (uint8_t)index;
    m.header.boxes = 1;
    m.header.append = 1;
    m.header.muar_index = muar_index;
    m.key.tag = STA_REC_KEY_V2;
    m.key.length = sizeof(m.key) - sizeof(m.key.key[0]);    // une seule clé
    m.key.ciphers = 1;
    m.key.key[0].cipher = CIPHER_AES_CCMP;
    m.key.key[0].size = sizeof(m.key.key[0]);
    m.key.key[0].key_index = key_index;
    m.key.key[0].key_size = 16;
    memcpy(m.key.key[0].key, key, 16);
    const char *problem = uni_command(c, UNI_STA_REC_UPDATE, &m, sizeof(m));
    memset(&m, 0, sizeof(m));           // ne pas laisser la clé sur la pile
    return problem;
}

// Les clés de l'échange : celle de nos trames avec la borne va dans sa case, celle
// des trames envoyées à tout le monde dans la nôtre
static const char *set_keys(void *card, const struct wifi_keys *keys)
{
    struct card *c = card;
    const char *problem = 0;
    mutex_lock(&c->busy);
    if (keys->set_pairwise) {
        c->step = "giving the pairwise key to the card";
        problem = set_key(c, WTBL_PEER, 0, keys->pairwise, 0);
    }
    if (!problem && keys->set_group) {
        c->step = "giving the group key to the card";
        problem = set_key(c, WTBL_RESERVED, 0xE, keys->group, keys->group_index);
    }
    if (problem) {
        kprintf("  wifi: keys refused while %s: %s (status %d)\n", c->step, problem,
                c->last_status);
        print_state(c);
    }
    // L'échange est fini : on rend le canal demandé pour s'associer. Le firmware y
    // reste de lui-même, puisque c'est celui du réseau qu'on lui a déclaré.
    if (c->join.channel_held)
        release_channel(c);
    // Avec les deux clés, le réseau peut passer : wlan0 « a un câble », et demande
    // aussitôt une adresse (DHCP)
    if (!problem && keys->set_pairwise && !c->join.keyed && !c->join.left) {
        c->join.keyed = 1;
        net_link_changed(&c->net, 1);
    }
    mutex_unlock(&c->busy);
    return problem;
}

// ── Les données ──
// Une trame Ethernet du noyau à émettre (net/ethernet.c) : on la range dans une
// trame Wi-Fi vers la borne, que la carte chiffre. Appelée sous net_lock.
static int net_send(struct net_device *d, const void *ethernet, int length)
{
    struct card *c = d->private;
    static uint8_t frame[MAX_FRAME + WIFI_DATA_HEADER];
    if (length < ETHERNET_HEADER || length > MAX_FRAME)
        return ERROR_INVALID;
    int error = ERROR_NETWORK_DOWN;
    mutex_lock(&c->busy);
    if (c->join.joined && c->join.keyed && !c->join.left) {
        uint32_t size = wifi_data_wrap(frame, ethernet, (uint32_t)length, c->join.bssid, 1);
        const char *problem = send_frame(c, frame, size, QUEUE_DATA,
                                         SEND_PROTECT | (c->slow ? SEND_FIXED_RATE : 0));
        error = problem ? ERROR_IO : 0;
        if (problem)
            c->join.dropped++;
        else
            c->join.data_sent++;
    }
    mutex_unlock(&c->busy);
    return error;
}

static void set_slow(void *card, int slow)
{
    struct card *c = card;
    c->slow = slow;
}

// Les chiffres de la dernière association, pour la commande wifi
static void join_counts(void *card, struct wifi_info *info)
{
    struct card *c = card;
    info->frames_sent = c->join.sent;
    info->send_reports = c->join.reports;
    info->send_errors = c->join.errors;
    info->frames_heard = c->join.from_ap;
    info->key_messages = c->join.key_messages;
    info->frames_decrypted = c->join.decrypted;
    info->frames_unreadable = c->join.unreadable;
    info->data_sent = c->join.data_sent;
    info->data_received = c->join.data_received;
    info->send_dropped = c->join.dropped;
    info->buffers_reclaimed = c->join.reclaimed;
    info->slow = (uint8_t)c->slow;
}

static const char *read_image(struct firmware_file *file, struct mt7902_image *image,
                              const char *name, int ram)
{
    char path[96];
    format_text(path, sizeof(path), MT7902_FIRMWARE_FOLDER "%s", name);
    const char *problem = firmware_file_load(file, path);
    if (!problem)
        problem = ram ? mt7902_ram_parse(image, file->data, file->size)
                      : mt7902_patch_parse(image, file->data, file->size);
    if (problem)
        kprintf("  wifi: %s: %s\n", path, problem);
    return problem;
}

// ── Le démarrage ──
static const char *start_card(struct card *c, int try)
{
    // 1. Trouver ses registres
    if (!c->window) {
        pci_enable(&c->pci);
        uint64_t address = pci_registers(&c->pci, 0);
        if (!address)
            return "the firmware gave it no address";
        c->window = vmm_map_device(address, WINDOW_SIZE);
    }
    if (read32(c, CONN_ON_LPCTL) == 0xFFFFFFFF)
        return "its registers do not answer";

    // 2. La prendre, lire qui elle est, la remettre à zéro
    if (!give_to_firmware(c))
        return "the card does not go back to its firmware";
    if (!take(c))
        return "could not take the card from its firmware";
    c->chip = read32(c, HW_CHIPID);
    c->revision = read32(c, HW_REV) & 0xFF;
    if (try == 1)
        kprintf("  wifi: chip 0x%x, revision 0x%02x, state 0x%x\n", c->chip, c->revision,
                read32(c, CONN_ON_MISC));
    if (c->chip != 0x7902)
        return "not a MT7902 (expected chip 0x7902)";
    if (!reset_wifi(c))
        return "the Wi-Fi part does not come back from its reset";
    window_write(c, HOST_INT_ENA, 0);
    // Sans interruption, on viendra voir la carte toutes les 2 ms : voir wait_response
    if (!c->interrupt_set) {
        c->interrupt = pci_set_interrupt(&c->pci, VECTOR_WIFI, on_interrupt);
        c->interrupt_set = 1;
    }
    write32(c, PCIE_MAC_INT_ENABLE, 0xFF);

    // 3. Lire les deux fichiers
    static struct mt7902_image patch, ram;      // trop gros pour la pile
    struct firmware_file patch_file, ram_file = { 0 };
    const char *problem = read_image(&patch_file, &patch, MT7902_PATCH_FILE, 0);
    if (!problem)
        problem = read_image(&ram_file, &ram, MT7902_RAM_FILE, 1);
    if (problem) {
        firmware_file_unload(&patch_file);
        firmware_file_unload(&ram_file);
        write32(c, PCIE_MAC_INT_ENABLE, 0);
        return "no firmware file";
    }
    uint64_t patch_bytes, ram_bytes;
    mt7902_image_sum(&patch, &patch_bytes);
    mt7902_image_sum(&ram, &ram_bytes);
    if (try == 1) {
        kprintf("  wifi: patch %s built %s, version 0x%x, %d regions, %lu bytes\n",
                patch.version, patch.build, patch.hw_sw_version, patch.count, patch_bytes);
        kprintf("  wifi: firmware %s built %s, %d regions, %lu bytes\n", ram.version, ram.build,
                ram.count, ram_bytes);
    }

    // 4. Les anneaux
    c->step = "preparing the rings";
    c->started = 1;
    if (!dma_disable(c, 1))
        problem = "the card stays busy before the rings are set";
    if (!problem)
        problem = prepare_rings(c);
    if (!problem) {
        dma_enable(c);
        // 5. Dire au futur firmware de fonctionner normalement, reprendre la carte
        //    par son second registre, et couper une économie d'énergie du lien
        write32(c, SWDEF_MODE, 0);
        write32(c, TOP_LPCR_HOST_BAND0, LPCR_DRV_OWN);
        if (!wait_bits(c, TOP_LPCR_HOST_BAND0, LPCR_FW_OWN, 0, 500))
            problem = "could not take the card before loading";
        set_bits(c, PCIE_MAC_PM, PCIE_MAC_PM_L0S_DIS);
    }

    // 6. Charger le correctif, puis le firmware
    uint64_t started = now_ms(), patch_ms = 0, ram_ms = 0, ready_ms = 0;
    int already = 0, patch_chunks = 0;
    if (!problem) {
        kprintf("  wifi: loading (interrupt %s, try %d of %d)...\n",
                c->interrupt ? "on" : "not available, polling", try, START_TRIES);
        // Si un firmware tournait déjà, il s'arrête et rend la main au programme
        // en ROM. La carte ne répond pas à cette commande.
        c->step = "sending the card back to its ROM";
        uint8_t power[4] = { 1 };
        problem = command(c, KIND_LOAD, CID_NIC_POWER_CTRL, power, sizeof(power), 0);
        if (!problem && !wait_bits(c, CONN_ON_MISC, MISC_FW_STATE, MISC_FW_PWR_ON, 1000))
            kprintf("  wifi: the ROM does not say it is ready (state 0x%x), trying anyway\n",
                    read32(c, CONN_ON_MISC));
    }
    if (!problem) {
        problem = load_patch(c, &patch, &already);
        patch_ms = now_ms() - started;
        patch_chunks = c->chunks;
    }
    if (!problem) {
        problem = load_ram(c, &ram);
        ram_ms = now_ms() - started - patch_ms;
    }
    firmware_file_unload(&patch_file);          // tout est dans la carte
    firmware_file_unload(&ram_file);
    if (!problem) {
        c->step = "waiting for the firmware to be ready";
        if (!wait_bits(c, CONN_ON_MISC, MISC_FW_N9_RDY, MISC_FW_N9_RDY, 1500))
            problem = "the firmware does not say it is ready";
        ready_ms = now_ms() - started;
    }
    // 7. Lui parler, puis 8. préparer sa radio, d'une traite. Rien ne s'affiche
    //    avant la fin : afficher prend des millisecondes, et Linux ne laisse aucun
    //    temps mort entre ces commandes.
    int elements = 0, asked = 0;
    int ready = !problem;
    if (!problem) {
        c->running = 1;
        c->ready_us = c->well_us = clock_us();
        c->well_command = c->commands;
        problem = ask_capability(c, &elements);
        asked = !problem;
    }
    if (!problem)
        problem = prepare_radio(c);

    if (ready) {
        if (already)
            kprintf("  wifi: patch already in the card, ");
        else
            kprintf("  wifi: patch %lu ms (%d chunks), ", patch_ms, patch_chunks);
        kprintf("firmware %lu ms (%d chunks), ready after %lu ms\n", ram_ms,
                c->chunks - patch_chunks, ready_ms);
    }
    print_noted(c);
    if (asked)
        kprintf("  wifi: MAC address %02x:%02x:%02x:%02x:%02x:%02x, %d capabilities, 6 GHz %s, "
                "%d interrupts\n", c->mac[0], c->mac[1], c->mac[2], c->mac[3], c->mac[4],
                c->mac[5], elements, c->has_6ghz ? "yes" : "no", c->interrupts);
    if (c->stuck)
        kprintf("  wifi: %d entries of the station table stayed busy\n", c->stuck);
    if (problem) {
        print_state(c);
        stop(c);
        return problem;
    }
    print_incident(c);
    return 0;
}

static void found(const struct pci_device *d)
{
    if (d->vendor != PCI_VENDOR_MEDIATEK || d->device != PCI_DEVICE_MT7902 || card_found)
        return;
    card.pci = *d;
    card_found = 1;
}

// make test-mt7902-firmware : sans carte, sous QEMU, on peut au moins vérifier que
// les deux fichiers sont sur le disque, qu'on sait les lire et les découper
static void firmware_test(void)
{
    static struct mt7902_image image;
    static const char *const names[] = { MT7902_PATCH_FILE, MT7902_RAM_FILE };
    uint64_t total = 0;
    for (int ram = 0; ram < 2; ram++) {
        struct firmware_file file;
        if (read_image(&file, &image, names[ram], ram)) {
            firmware_file_unload(&file);
            kprintf("mt7902 firmware test FAILED\n");
            return;
        }
        // La somme de tous les octets à charger : la cible du test la compare à
        // celle que Linux calcule sur les mêmes fichiers
        uint64_t bytes, sum = mt7902_image_sum(&image, &bytes);
        kprintf("  wifi: %s %s built %s, %d regions, %lu bytes\n", ram ? "firmware" : "patch",
                image.version, image.build, image.count, bytes);
        total += sum;
        firmware_file_unload(&file);
    }
    kprintf("mt7902 firmware test passed, sum %lu\n", total);
}

// make test-wifi-scan : la liste des réseaux (net/wifi_scan.c), puis le chemin d'une
// trame dans ce pilote, avec un tampon fait comme la carte les fait
static void scan_test(void)
{
    struct card *c = &card;
    int ok = wifi_scan_test();

    static uint8_t m[160];
    static const char name[] = "mt7902-test";
    memset(m, 0, sizeof(m));
    // Le descripteur : groupes 4, 2 et 3, deux octets de remplissage, canal 44
    uint32_t at = 24 + 16 + 8;
    m[at + 4] = 100;                    // antenne 0 : (100 - 220) / 2 = -60 dBm
    m[at + 5] = 120;                    // antenne 1 : -50 dBm, la meilleure
    at += 8 + 2;
    uint32_t frame = at;
    m[at] = 0x80;                       // une balise
    m[at + 16] = 0x02;                  // BSSID 02:00:00:00:00:99
    m[at + 21] = 0x99;
    at += 24 + 12;
    m[at++] = 0;                        // l'élément 0 : le nom du réseau
    m[at++] = sizeof(name) - 1;
    memcpy(m + at, name, sizeof(name) - 1);
    at += sizeof(name) - 1;
    uint32_t rxd[4] = {
        at | (uint32_t)RXD0_TYPE_FRAME << 27, RXD1_GROUP_4 | RXD1_GROUP_2 | RXD1_GROUP_3,
        1u << 14, 44u << 8,
    };
    memcpy(m, rxd, sizeof(rxd));

    wifi_scan_start();
    c->antennas = 2;
    ok &= !dispatch(c, m, at + 8, 0);   // le tampon est plus long que la trame
    static struct wifi_network list[2];
    ok &= wifi_scan_results(list, 2) == 1 && c->frames == 1 && c->announcements == 1;
    ok &= list[0].band == 5 && list[0].channel == 44 && list[0].signal == -50
       && list[0].bssid[5] == 0x99 && !list[0].security;
    for (unsigned i = 0; i < sizeof(name); i++)
        ok &= list[0].ssid[i] == name[i];
    (void)frame;

    // Une trame de données traduite en Ethernet n'entre pas dans la liste
    rxd[2] |= RXD2_HDR_TRANS;
    memcpy(m, rxd, sizeof(rxd));
    m[frame + 21] = 0x98;
    ok &= !dispatch(c, m, at, 0) && wifi_scan_count() == 1 && c->frames == 2;

    // Les messages : la fin de la recherche, puis la réponse à la commande 5
    struct event_header e;
    memset(&e, 0, sizeof(e));
    e.rxd[0] = sizeof(e) | (uint32_t)RXD0_TYPE_EVENT << 27;
    e.eid = EVENT_SCAN_DONE;
    ok &= !dispatch(c, (const uint8_t *)&e, sizeof(e), 5) && c->scan_done;
    e.eid = 0x01;
    e.sequence = 5;
    ok &= dispatch(c, (const uint8_t *)&e, sizeof(e), 5);
    ok &= !dispatch(c, (const uint8_t *)&e, sizeof(e), 6) && c->noted_count == 1;

    // Une ligne du journal du firmware : les caractères illisibles deviennent des espaces
    static struct __attribute__((packed, aligned(4))) {
        struct event_header e;
        struct debug_message d;
        char text[12];
    } line;
    memset(&line, 0, sizeof(line));
    line.e.rxd[0] = sizeof(line) | (uint32_t)RXD0_TYPE_EVENT << 27;
    line.e.eid = EVENT_DBG_MSG;
    line.d.type = DEBUG_MESSAGE_LOG;
    line.d.length = sizeof(line.text);
    memcpy(line.text, "ser\0\0start\n", sizeof(line.text));
    static const char expected[] = "ser start ";
    ok &= !dispatch(c, (const uint8_t *)&line, sizeof(line), 5) && c->logs == 1
       && c->noted_count == 1;
    for (unsigned i = 0; i < sizeof(expected); i++)
        ok &= c->log[0][i] == expected[i];

    // La surveillance de la carte et la réparation de son firmware (watch, recover),
    // sur de faux registres : de la mémoire, qui garde ce qu'on y écrit. Cela suffit
    // à suivre tout le chemin, pas à dire que la vraie carte répondra ainsi.
    const uint32_t on = GLO_TX_DMA_EN | GLO_RX_DMA_EN;
    uint8_t *fake = shared_pages(c, WINDOW_SIZE / PAGE_SIZE);
    if (fake) {
        memset(fake, 0, WINDOW_SIZE);
        c->window = fake;
        ok &= !prepare_rings(c);
        dma_enable(c);
        c->running = 1;
        c->ready_us = c->well_us = clock_us();
        c->step = "testing";
        ok &= !watch(c, 0) && !c->incidents;
        // Le firmware coupe les anneaux, et toute sa réparation est déjà annoncée
        clear_bits(c, GLO_CFG, on);
        window_write(c, MCU_CMD, MCU_CMD_STOP_DMA | MCU_CMD_RESET_DONE | MCU_CMD_RECOVERY_DONE
                     | MCU_CMD_NORMAL_STATE);
        c->tx_command.head = 5;
        ok &= !watch(c, 1) && c->incidents == 1 && c->repairs == 1 && c->restarted == 1;
        ok &= c->repair.answer == HOST_EVENT && read32(c, HOST_EVENT) == HOST_EVENT_RESET_DONE;
        ok &= (window_read(c, GLO_CFG) & on) == on && !c->tx_command.head;
        ok &= c->rx_event.head == c->rx_event.count - 1 && !c->rx_event.tail;
        // Les anneaux coupés sans que le firmware demande rien : on les remet
        window_write(c, MCU_CMD, 0);
        c->mcu_pending = 0;
        clear_bits(c, GLO_CFG, on);
        ok &= !watch(c, 0) && c->incidents == 2 && c->silent == 1 && c->repairs == 1;
        ok &= (window_read(c, GLO_CFG) & on) == on;
        // Il demande à être rechargé : ce n'est pas réparable ici
        window_write(c, MCU_CMD, MCU_CMD_STOP_DMA_RELOAD);
        ok &= watch(c, 0) != 0 && c->incidents == 3;
        print_incident(c);
        free_shared(c);
    } else {
        ok = 0;
    }

    memset(c, 0, sizeof(*c));           // la vraie carte repart d'un état neuf
    wifi_scan_start();
    kprintf(ok ? "wifi scan test passed\n" : "wifi scan test FAILED\n");
}

int mt7902_init(void)
{
    char option[4];
    if (fw_cfg_read("opt/denyx/wifitest", option, sizeof(option))) {
        firmware_test();
        scan_test();
        wifi_test_device();             // pour make test-wifi-command
    }
    pci_scan(found);
    if (!card_found)
        return 0;
    struct card *c = &card;
    uint32_t subsystem = pci_config_read(&c->pci, PCI_REG_SUBSYSTEM);
    kprintf("  wifi %02x:%02x.%d: MediaTek MT7902 (%04x:%04x, subsystem %04x:%04x, rev %02x)\n",
            c->pci.bus, c->pci.slot, c->pci.function, c->pci.vendor, c->pci.device,
            subsystem & 0xFFFF, subsystem >> 16,
            pci_config_read(&c->pci, PCI_REG_REVISION) & 0xFF);
    // Linux recommence tout, jusqu'à dix fois, quand le démarrage échoue : la carte
    // est remise à zéro et son firmware rechargé (mt7921_init_hardware)
    const char *problem = 0;
    for (int try = 1; try <= START_TRIES; try++) {
        problem = start_card(c, try);
        int started = c->started;
        if (!problem) {
            kprintf("  wifi: FIRMWARE RUNNING\n");
            rest(c);
            // La carte marche : les programmes peuvent s'en servir (SYS_WIFI)
            struct wifi_device device = { .driver = "mt7902", .card = c, .scan = scan_again,
                                          .join = join, .leave = leave, .counts = join_counts,
                                          .set_slow = set_slow,
                                          .send_key_message = send_key_message,
                                          .set_keys = set_keys };
            memcpy(device.mac, c->mac, sizeof(device.mac));
            wifi_register(&device);
            // Et le reste du noyau y voit une carte réseau, sans câble tant qu'on
            // n'est pas connecté à une borne
            memcpy(c->net.name, "wlan0", 6);
            c->net.driver = "mt7902";
            memcpy(c->net.mac, c->mac, 6);
            c->net.quiet = 1;           // la commande wifi annonce elle-même l'adresse
            c->net.send = net_send;
            c->net.private = c;
            net_add(&c->net);
            thread_create("wifi", listener, c);
            return 1;
        }
        if (!started || try == START_TRIES)
            kprintf("  wifi: NOT WORKING, %s\n", problem);
        forget(c);
        if (!started)
            break;                      // rien à attendre d'un second essai
        if (try < START_TRIES)
            kprintf("  wifi: try %d failed (%s), starting the card again\n", try, problem);
    }
    return 0;
}
