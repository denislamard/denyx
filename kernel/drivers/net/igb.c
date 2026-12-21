// kernel/drivers/net/igb.c : la carte réseau Intel 82576 (pilote « igb »)
//
// C'est celle que QEMU imite avec « -device igb ». Comme le contrôleur USB, elle lit
// et écrit la mémoire elle-même, dans deux anneaux de « descripteurs » de 16 octets :
//
//   réception   on lui donne des tampons vides ; elle y range chaque trame arrivée,
//               puis met le bit DD (« descriptor done ») de son descripteur
//   émission    on écrit l'adresse et la taille d'une trame ; elle l'envoie, puis
//               met DD à son tour
//
// Deux registres par anneau : la tête (head), où la carte en est, et la queue
// (tail), jusqu'où on lui a préparé du travail. On n'écrit que la queue.
//
// À l'émission, on utilise les descripteurs les plus simples, dits « legacy » :
//   adresse (8), longueur (2), (1), commande (1), état (1), (3)
// À la réception, ceux dits « avancés », les seuls que QEMU sait remplir. La carte
// écrit sa réponse par-dessus ce qu'on lui a donné :
//   donné       adresse du tampon (8), adresse pour l'en-tête seul (8), ici 0
//   rendu       (8), état et erreurs (4), longueur (2), (2)
//
// Le pilote a son thread, réveillé par l'interruption de la carte. Il revient aussi
// voir de lui-même toutes les 10 ms, au cas où l'interruption ne viendrait pas.
#include "drivers/net/igb.h"
#include "drivers/pci.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "net/net.h"
#include "sched/scheduler.h"

#define VECTOR_NET      (VECTOR_IRQ + 24)       // après ceux de l'USB
#define MAX_CARDS       4
#define REGISTERS_SIZE  0x20000
#define DESCRIPTORS     256                     // par anneau : une page
#define BUFFER          2048

// Les registres
#define CTRL            0x0000
#define STATUS          0x0008
#define EERD            0x0014                  // lire l'EEPROM, où est l'adresse MAC
#define CTRL_EXT        0x0018
#define MDIC            0x0020                  // parler au PHY, la partie qui gère le câble
#define ICR             0x00C0                  // causes d'interruption ; lire les efface
                                                // (aussi en 0x1500, mais pas chez QEMU)
#define IMS             0x00D0                  // interruptions voulues
#define IMC             0x00D8                  // interruptions coupées
#define EICR            0x1580                  // les mêmes, regroupées : file n, ou « autre »
#define EIMS            0x1524
#define EIMC            0x1528
#define RCTL            0x0100
#define TCTL            0x0400
#define RDBAL           0xC000                  // l'anneau de réception n° 0
#define RDBAH           0xC004
#define RDLEN           0xC008
#define SRRCTL          0xC00C
#define RDH             0xC010
#define RDT             0xC018
#define RXDCTL          0xC028
#define TDBAL           0xE000                  // l'anneau d'émission n° 0
#define TDBAH           0xE004
#define TDLEN           0xE008
#define TDH             0xE010
#define TDT             0xE018
#define TXDCTL          0xE028
#define MTA             0x5200                  // les groupes acceptés (multicast)
#define RAL             0x5400                  // notre adresse MAC
#define RAH             0x5404

#define CTRL_LINK_UP    (1u << 6)
#define CTRL_RESET      (1u << 26)
#define STATUS_LINK     (1u << 1)
#define EXT_DRIVER_LOADED (1u << 28)
#define MDIC_WRITE      (1u << 26)
#define MDIC_READY      (1u << 28)
#define PHY_ADDRESS     (1u << 21)
#define PHY_AUTO        0x1340                  // négocier la vitesse, et recommencer
#define QUEUE_ENABLE    (1u << 25)
#define RCTL_ENABLE     (1u << 1)
#define RCTL_BROADCAST  (1u << 15)
#define RCTL_STRIP_CRC  (1u << 26)
#define TCTL_ENABLE     (1u << 1)
#define TCTL_PAD        (1u << 3)
#define INT_TX_DONE     (1u << 0)
#define INT_LINK        (1u << 2)
#define INT_RX_LOW      (1u << 4)
#define INT_RX_OVERRUN  (1u << 6)
#define INT_RX          (1u << 7)
#define DD              (1u << 0)               // état : fait
#define RX_END          (1u << 1)               // état : fin de la trame
#define RX_ERRORS       0xFFF00000u             // état : les bits d'erreur
#define ADVANCED        (1u << 25)              // SRRCTL : descripteurs avancés
#define TX_END          (1u << 0)               // commande : fin de la trame
#define TX_CRC          (1u << 1)               // commande : ajouter le code de contrôle
#define TX_REPORT       (1u << 3)               // commande : mettre DD une fois envoyée

struct rx_descriptor {
    uint64_t address;               // devient des informations qu'on n'utilise pas
    uint32_t status;                // ces 8 octets : l'adresse pour l'en-tête seul
    uint16_t length, vlan;
};

struct tx_descriptor {
    uint64_t address;
    uint16_t length;
    uint8_t offset, command, status, start;
    uint16_t special;
};
_Static_assert(sizeof(struct rx_descriptor) == 16 && sizeof(struct tx_descriptor) == 16,
               "igb: wrong descriptor size");

struct card {
    struct pci_device pci;
    volatile uint8_t *registers;
    volatile struct rx_descriptor *rx;
    volatile struct tx_descriptor *tx;
    uint8_t *rx_buffers[DESCRIPTORS], *tx_buffers[DESCRIPTORS];
    int rx_next;                    // le prochain que la carte remplira
    int tx_next, tx_clean;          // le prochain libre ; le plus ancien en cours
    struct spinlock lock;           // l'émission, et ce qui suit
    struct thread_queue waiting;
    int signal, interrupts_seen;
    struct net_device net;
};

static struct card *cards[MAX_CARDS];
static int card_count;

static uint32_t read32(struct card *c, uint32_t at)
{
    return *(volatile uint32_t *)(c->registers + at);
}

static void write32(struct card *c, uint32_t at, uint32_t v)
{
    __asm__ volatile ("" : : : "memory");
    *(volatile uint32_t *)(c->registers + at) = v;
}

// Les cartes de la famille 82576
static int is_igb(const struct pci_device *d)
{
    static const uint16_t ids[] = { 0x10C9, 0x10E6, 0x10E7, 0x10E8, 0x150A, 0x1518, 0x1526 };
    if (d->vendor != 0x8086)
        return 0;
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (d->device == ids[i])
            return 1;
    return 0;
}

static void found(const struct pci_device *d)
{
    if (!is_igb(d) || card_count == MAX_CARDS)
        return;
    struct card *c = kmalloc(sizeof(*c));
    if (!c)
        return;
    memset(c, 0, sizeof(*c));
    c->pci = *d;
    cards[card_count++] = c;
}

static void on_interrupt(struct interrupt_frame *f)
{
    struct card *c = cards[f->vector - VECTOR_NET];
    read32(c, EICR);                    // l'acquitte
    read32(c, ICR);
    uint64_t flags = spin_lock(&c->lock);
    c->signal = 1;
    c->interrupts_seen = 1;
    wake_one(&c->waiting);
    spin_unlock(&c->lock, flags);
}

// Le mot n° n de l'EEPROM
static uint16_t eeprom_read(struct card *c, int n)
{
    write32(c, EERD, (uint32_t)n << 2 | 1);
    for (int i = 0; i < 1000; i++) {
        uint32_t v = read32(c, EERD);
        if (v & 2)
            return (uint16_t)(v >> 16);
        thread_sleep_ms(1);
    }
    return 0;
}

static void read_mac(struct card *c)
{
    uint32_t low = read32(c, RAL), high = read32(c, RAH);
    if (high & 1u << 31) {              // déjà rangée par la carte à son démarrage
        for (int i = 0; i < 4; i++)
            c->net.mac[i] = (uint8_t)(low >> (8 * i));
        c->net.mac[4] = (uint8_t)high;
        c->net.mac[5] = (uint8_t)(high >> 8);
        return;
    }
    for (int i = 0; i < 3; i++) {
        uint16_t w = eeprom_read(c, i);
        c->net.mac[2 * i] = (uint8_t)w;
        c->net.mac[2 * i + 1] = (uint8_t)(w >> 8);
    }
    write32(c, RAL, c->net.mac[0] | c->net.mac[1] << 8 | c->net.mac[2] << 16
                    | (uint32_t)c->net.mac[3] << 24);
    write32(c, RAH, c->net.mac[4] | c->net.mac[5] << 8 | 1u << 31);
}

// ── Émission ──
// Rend les descripteurs que la carte a fini d'envoyer
static void clean_tx(struct card *c)
{
    while (c->tx_clean != c->tx_next && c->tx[c->tx_clean].status & DD)
        c->tx_clean = (c->tx_clean + 1) % DESCRIPTORS;
}

static int send(struct net_device *d, const void *frame, int length)
{
    struct card *c = d->private;
    if (!c || length > BUFFER)
        return ERROR_INVALID;
    uint64_t flags = spin_lock(&c->lock);
    clean_tx(c);
    int next = (c->tx_next + 1) % DESCRIPTORS;
    if (next == c->tx_clean) {          // l'anneau est plein : la trame est perdue
        spin_unlock(&c->lock, flags);
        d->dropped++;
        return 0;
    }
    volatile struct tx_descriptor *t = &c->tx[c->tx_next];
    memcpy(c->tx_buffers[c->tx_next], frame, (size_t)length);
    t->address = virt_to_phys(c->tx_buffers[c->tx_next]);
    t->length = (uint16_t)length;
    t->offset = 0;
    t->status = 0;
    t->command = TX_END | TX_CRC | TX_REPORT;
    c->tx_next = next;
    write32(c, TDT, (uint32_t)next);
    spin_unlock(&c->lock, flags);
    return 0;
}

// ── Réception ──
static void receive_all(struct card *c)
{
    for (;;) {
        volatile struct rx_descriptor *r = &c->rx[c->rx_next];
        if (!(r->status & DD))
            break;
        // Une trame en plusieurs morceaux n'arrive pas : elles font toutes moins de 2 Ko
        if (r->status & RX_END && !(r->status & RX_ERRORS))
            net_receive(&c->net, c->rx_buffers[c->rx_next], r->length);
        r->address = virt_to_phys(c->rx_buffers[c->rx_next]);
        r->length = r->vlan = 0;
        r->status = 0;
        write32(c, RDT, (uint32_t)c->rx_next);  // rendu à la carte
        c->rx_next = (c->rx_next + 1) % DESCRIPTORS;
    }
}

static void serve(void *argument)
{
    struct card *c = argument;
    int link = c->net.link;
    for (;;) {
        uint64_t flags = spin_lock(&c->lock);
        if (!c->signal)
            wait_on_ms(&c->waiting, &c->lock, c->interrupts_seen ? 1000 : 10);
        c->signal = 0;
        spin_unlock(&c->lock, flags);
        receive_all(c);
        int now = (read32(c, STATUS) & STATUS_LINK) != 0;
        if (now != link) {
            link = now;
            kprintf("%s: %s\n", c->net.name, link ? "link up" : "link down");
            net_link_changed(&c->net, link);
        }
    }
}

// ── Le démarrage ──
static uint64_t new_pages(int count)
{
    uint64_t p = pmm_alloc((uint64_t)count);
    if (p)
        memset(phys_to_virt(p), 0, (size_t)count * PAGE_SIZE);
    return p;
}

static const char *start_card(struct card *c, int n)
{
    pci_enable(&c->pci);
    uint64_t address = pci_registers(&c->pci, 0);
    if (!address)
        return "the firmware gave it no address";
    c->registers = vmm_map_device(address, REGISTERS_SIZE);
    if (read32(c, STATUS) == 0xFFFFFFFF)
        return "its registers do not answer";

    // Remise à zéro, toutes interruptions coupées
    write32(c, IMC, 0xFFFFFFFF);
    write32(c, EIMC, 0xFFFFFFFF);
    write32(c, CTRL, read32(c, CTRL) | CTRL_RESET);
    thread_sleep_ms(10);
    for (int i = 0; i < 100 && read32(c, CTRL) & CTRL_RESET; i++)
        thread_sleep_ms(1);
    write32(c, IMC, 0xFFFFFFFF);
    read32(c, ICR);
    write32(c, CTRL_EXT, read32(c, CTRL_EXT) | EXT_DRIVER_LOADED);
    write32(c, CTRL, read32(c, CTRL) | CTRL_LINK_UP);
    // Le PHY s'accorde avec l'autre bout du câble sur la vitesse : on lui demande de
    // recommencer, la remise à zéro l'a arrêté
    write32(c, MDIC, MDIC_WRITE | PHY_ADDRESS | PHY_AUTO);
    for (int i = 0; i < 100 && !(read32(c, MDIC) & MDIC_READY); i++)
        thread_sleep_ms(1);
    read_mac(c);
    for (int i = 0; i < 128; i++)
        write32(c, MTA + 4 * (uint32_t)i, 0);

    // Les anneaux et leurs tampons : deux tampons par page
    uint64_t rx = new_pages(1), tx = new_pages(1);
    if (!rx || !tx)
        return "out of memory";
    c->rx = phys_to_virt(rx);
    c->tx = phys_to_virt(tx);
    for (int i = 0; i < DESCRIPTORS; i += 2) {
        uint64_t a = new_pages(1), b = new_pages(1);
        if (!a || !b)
            return "out of memory";
        c->rx_buffers[i] = phys_to_virt(a);
        c->rx_buffers[i + 1] = c->rx_buffers[i] + BUFFER;
        c->tx_buffers[i] = phys_to_virt(b);
        c->tx_buffers[i + 1] = c->tx_buffers[i] + BUFFER;
    }
    for (int i = 0; i < DESCRIPTORS; i++)
        c->rx[i].address = virt_to_phys(c->rx_buffers[i]);

    write32(c, RDBAL, (uint32_t)rx);
    write32(c, RDBAH, (uint32_t)(rx >> 32));
    write32(c, RDLEN, DESCRIPTORS * 16);
    write32(c, SRRCTL, BUFFER / 1024 | ADVANCED);   // tampons de 2 Ko
    write32(c, RDH, 0);
    write32(c, RDT, 0);
    write32(c, RXDCTL, read32(c, RXDCTL) | QUEUE_ENABLE);
    for (int i = 0; i < 100 && !(read32(c, RXDCTL) & QUEUE_ENABLE); i++)
        thread_sleep_ms(1);
    write32(c, RDT, DESCRIPTORS - 1);           // tous sauf un : tête = queue voudrait dire vide
    write32(c, RCTL, RCTL_ENABLE | RCTL_BROADCAST | RCTL_STRIP_CRC);

    write32(c, TDBAL, (uint32_t)tx);
    write32(c, TDBAH, (uint32_t)(tx >> 32));
    write32(c, TDLEN, DESCRIPTORS * 16);
    write32(c, TDH, 0);
    write32(c, TDT, 0);
    write32(c, TXDCTL, read32(c, TXDCTL) | QUEUE_ENABLE);
    for (int i = 0; i < 100 && !(read32(c, TXDCTL) & QUEUE_ENABLE); i++)
        thread_sleep_ms(1);
    write32(c, TCTL, TCTL_ENABLE | TCTL_PAD | 0x0Fu << 4 | 0x3Fu << 12);

    pci_set_interrupt(&c->pci, VECTOR_NET + n, on_interrupt);
    // Deux étages : les causes (ICR), puis les groupes (EICR) : la file 0 (bit 0),
    // et « autre chose » (bit 31), comme le câble
    write32(c, IMS, INT_TX_DONE | INT_LINK | INT_RX_LOW | INT_RX_OVERRUN | INT_RX);
    write32(c, EIMS, 1u << 0 | 1u << 31);

    format_text(c->net.name, sizeof(c->net.name), "eth%d", n);
    c->net.driver = "igb";
    c->net.send = send;
    c->net.private = c;
    // Le lien met un moment à s'établir
    for (int i = 0; i < 300 && !(read32(c, STATUS) & STATUS_LINK); i++)
        thread_sleep_ms(10);
    c->net.link = (read32(c, STATUS) & STATUS_LINK) != 0;
    return 0;
}

int igb_init(void)
{
    int working = 0;
    pci_scan(found);
    for (int i = 0; i < card_count; i++) {
        struct card *c = cards[i];
        const char *problem = start_card(c, i);
        if (problem) {
            kprintf("  igb %02x:%02x.%d: NOT WORKING, %s\n", c->pci.bus, c->pci.slot,
                    c->pci.function, problem);
            continue;
        }
        net_add(&c->net);
        thread_create("igb", serve, c);
        working++;
    }
    return working;
}
