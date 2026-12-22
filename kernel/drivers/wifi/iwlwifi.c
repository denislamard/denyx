// kernel/drivers/wifi/iwlwifi.c : la carte Wi-Fi Intel BE200 (pilote « iwlwifi »)
//
// Pour l'instant, ce pilote fait la première étape du Wi-Fi : trouver la carte,
// lui donner son microcode et attendre qu'il dise « je suis en vie ». Il ne cherche
// pas encore les réseaux et n'émet rien.
//
// La carte est un petit ordinateur (voir iwlwifi_firmware.h). On lui parle de deux
// façons :
//
//   ses registres     16 Ko à l'adresse donnée par le PCI : des interrupteurs et
//                     des voyants. Suffisant pour la réveiller et la lancer.
//   notre mémoire     tout le reste. La carte lit et écrit elle-même dans la RAM
//                     du PC (« DMA ») : on lui prépare des structures, on lui donne
//                     leur adresse PHYSIQUE, et elle vient se servir.
//
// Le démarrage, dans l'ordre :
//
//   1. Prendre la carte : un bit dit qu'elle appartient au pilote. Puis la remettre
//      à zéro et la réveiller (elle dort tant qu'on ne lui demande rien).
//   2. Préparer en mémoire :
//        - les morceaux du microcode, recopiés du fichier ;
//        - un anneau de tampons vides, où la carte rangera ses messages, et un
//          anneau de comptes rendus, où elle dit lesquels elle a remplis ;
//        - un anneau pour nos commandes (vide pour l'instant) ;
//        - une fiche, struct context_info, qui donne l'adresse de tout cela.
//   3. Écrire l'adresse de la fiche dans un registre et lancer le programme que la
//      carte a en ROM. Il lit la fiche, exécute le « chargeur d'image » fourni dans
//      le fichier, qui vérifie la signature d'Intel puis copie le microcode dans la
//      mémoire de la carte et le démarre. On n'a plus qu'à attendre.
//   4. La carte interrompt une première fois : le programme en ROM a lu la fiche.
//      On lui donne alors les tampons vides.
//   5. Elle interrompt encore : un message est arrivé dans un tampon. C'est
//      « alive », avec l'état 0xCAFE si tout va bien. Le microcode tourne.
//
// La suite des opérations, les registres et les structures viennent du pilote
// d'Intel pour Linux (pcie/trans.c, pcie/trans-gen2.c, pcie/ctxt-info-v2.c,
// pcie/rx.c) : voir la mention dans iwlwifi_hardware.h. Ce pilote suit le chemin
// des cartes de la famille « Bz », dont la BE200 fait partie.
//
// QEMU n'imite pas cette carte. Chaque étape affiche donc ce qu'elle a lu : en cas
// d'échec sur un vrai PC, une photo de l'écran dit où on s'est arrêté.
#include "drivers/wifi/iwlwifi.h"
#include "arch/x86_64/cpu.h"
#include "drivers/clock.h"
#include "drivers/fw_cfg.h"
#include "drivers/pci.h"
#include "drivers/wifi/iwlwifi_firmware.h"
#include "drivers/wifi/iwlwifi_hardware.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"

#define VECTOR_WIFI     (VECTOR_IRQ + 28)       // après ceux du réseau
#define REGISTERS_SIZE  0x4000
#define ALIVE_WAIT_MS   3000                    // Linux en attend 2000
#define STOCK_ANYWAY_MS 1000
#define MAX_BLOCKS      16
#define MAX_NOTED       4

#define PCI_VENDOR_INTEL 0x8086
#define PCI_DEVICE_BE200 0x272B
#define PCI_REG_REVISION 0x08
#define PCI_REG_SUBSYSTEM 0x2C

struct card {
    struct pci_device pci;
    volatile uint8_t *registers;
    uint32_t hw_rev, rf_id;

    // La mémoire partagée avec la carte, à rendre si le démarrage échoue
    struct {
        uint64_t address, pages;
    } blocks[MAX_BLOCKS];
    int block_count;

    struct context_info *context;
    struct prph_scratch *scratch;
    volatile struct prph_info *info;
    uint64_t loader;                // adresse physique de la copie du chargeur d'image

    // La réception. Les tampons portent les numéros 1 à RX_RING_SIZE - 1 : un
    // anneau n'est jamais plein, sinon on le croirait vide.
    struct rx_free *rx_free;        // les tampons vides qu'on donne
    volatile struct rx_used *rx_used;   // ceux que la carte a remplis
    volatile uint16_t *rx_closed;   // jusqu'où elle a écrit dans rx_used
    uint8_t *rx_buffers;            // RX_RING_SIZE pages à la suite
    uint32_t rx_read, rx_write, rx_written;
    int rx_stocked, rx_fragment;

    // L'interruption réveille le thread qui attend
    struct spinlock lock;
    struct thread_queue waiting;
    int signal, interrupts;

    // Ce qui s'est passé depuis le lancement
    uint32_t fh_seen, hw_seen;      // toutes les causes vues
    uint64_t rom_alive_ms, alive_ms;
    int stocked_anyway, bad_ids, messages;
    int alive_received;
    uint32_t alive_size;
    struct alive alive;
    struct {
        uint8_t group, command;
        uint32_t size;
    } noted[MAX_NOTED];             // les autres messages, pour les afficher
};

static struct card card;            // une seule carte Wi-Fi par PC
static int card_found;

// ── Les registres ──
static uint32_t read32(struct card *c, uint32_t at)
{
    return *(volatile uint32_t *)(c->registers + at);
}

static void write32(struct card *c, uint32_t at, uint32_t v)
{
    *(volatile uint32_t *)(c->registers + at) = v;
}

static void write8(struct card *c, uint32_t at, uint8_t v)
{
    c->registers[at] = v;
}

static void write64(struct card *c, uint32_t at, uint64_t v)
{
    write32(c, at, (uint32_t)v);
    write32(c, at + 4, (uint32_t)(v >> 32));
}

static void set_bits(struct card *c, uint32_t at, uint32_t bits)
{
    write32(c, at, read32(c, at) | bits);
}

static void clear_bits(struct card *c, uint32_t at, uint32_t bits)
{
    write32(c, at, read32(c, at) & ~bits);
}

// Des attentes trop courtes pour dormir : on regarde l'horloge en boucle
static void wait_us(uint64_t us)
{
    uint64_t end = clock_us() + us;
    while (clock_us() < end)
        cpu_pause();
}

// Attend que les bits `mask` du registre valent `bits`. Renvoie 0 si ce n'est
// pas arrivé en `us` microsecondes.
static int wait_bits(struct card *c, uint32_t at, uint32_t mask, uint32_t bits, uint64_t us)
{
    uint64_t end = clock_us() + us;
    for (;;) {
        if ((read32(c, at) & mask) == bits)
            return 1;
        if (clock_us() >= end)
            return 0;
        wait_us(10);
    }
}

// Les registres indirects ne répondent que si la carte est réveillée : on lui
// demande de le rester, le temps de s'en servir
static int hold_awake(struct card *c)
{
    set_bits(c, CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
    wait_us(2);
    return wait_bits(c, CSR_GP_CNTRL, GP_MAC_STATUS, GP_MAC_STATUS, 15000);
}

static void let_sleep(struct card *c)
{
    clear_bits(c, CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
}

static uint32_t prph_read(struct card *c, uint32_t address)
{
    write32(c, HBUS_PRPH_RADDR, (address & PRPH_ADDRESS_MASK) | PRPH_4_BYTES);
    return read32(c, HBUS_PRPH_RDAT);
}

static void prph_write(struct card *c, uint32_t address, uint32_t v)
{
    write32(c, HBUS_PRPH_WADDR, (address & PRPH_ADDRESS_MASK) | PRPH_4_BYTES);
    write32(c, HBUS_PRPH_WDAT, v);
}

// ── La mémoire partagée ──
// `count` pages à la suite, remplies de zéros, ou 0. La carte refuse un bloc à
// cheval sur un multiple de 4 Go : on en demande alors un autre.
static void *shared_pages(struct card *c, uint64_t count)
{
    if (c->block_count == MAX_BLOCKS)
        return 0;
    uint64_t address = 0;
    for (int tries = 0; tries < 3; tries++) {
        uint64_t p = pmm_alloc(count);
        if (address)
            pmm_free(address, count);   // seulement après, pour ne pas ravoir le même
        address = p;
        if (!p || p >> 32 == (p + count * PAGE_SIZE - 1) >> 32)
            break;
    }
    if (!address)
        return 0;
    if (address >> 32 != (address + count * PAGE_SIZE - 1) >> 32) {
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

// ── Prendre, remettre à zéro, réveiller ──
static int try_to_own(struct card *c)
{
    set_bits(c, CSR_HW_IF_CONFIG, HW_IF_PCI_OWN);
    if (!wait_bits(c, CSR_HW_IF_CONFIG, HW_IF_PCI_OWN, HW_IF_PCI_OWN, 50))
        return 0;
    set_bits(c, CSR_MBOX_SET, MBOX_OS_ALIVE);
    return 1;
}

// Sur certains PC, un autre programme du fabricant (« ME ») se sert aussi de la
// carte : on lui demande de la laisser, et on insiste pendant deux secondes
static int own(struct card *c)
{
    if (try_to_own(c))
        return 1;
    set_bits(c, CSR_DBG_LINK_PWR_MGMT, LINK_PWR_MGMT_DISABLED);
    thread_sleep_ms(2);
    for (int round = 0; round < 10; round++) {
        set_bits(c, CSR_HW_IF_CONFIG, HW_IF_WAKE_ME);
        for (int ms = 0; ms < 150; ms++) {
            if (try_to_own(c))
                return 1;
            thread_sleep_ms(1);
        }
        thread_sleep_ms(25);
    }
    return 0;
}

static void reset(struct card *c)
{
    set_bits(c, CSR_GP_CNTRL, GP_SW_RESET);
    thread_sleep_ms(15);
}

// De « éteinte » à « active » : ses horloges tournent, ses registres indirects
// répondent. Le microcode, lui, ne tourne pas encore.
static int activate(struct card *c)
{
    set_bits(c, CSR_GP_CNTRL, GP_MAC_ACCESS_REQ | GP_MAC_INIT);
    return wait_bits(c, CSR_GP_CNTRL, GP_MAC_STATUS, GP_MAC_STATUS, 25000);
}

// Quelques réglages du lien PCI Express, que Linux fait à chaque réveil : les
// économies d'énergie « L0s » rendent ces cartes instables
static int wake(struct card *c)
{
    set_bits(c, CSR_GIO_CHICKEN_BITS, GIO_CHICKEN_L1A_NO_L0S_RX);
    set_bits(c, CSR_DBG_HPET_MEM, DBG_HPET_MEM_VALUE);
    set_bits(c, CSR_HW_IF_CONFIG, HW_IF_HAP_WAKE);
    set_bits(c, CSR_GIO, GIO_L0S_DISABLED);
    return activate(c);
}

// ── Les interruptions ──
static void mask_interrupts(struct card *c)
{
    write32(c, MSIX_FH_MASK, FH_USED);
    write32(c, MSIX_HW_MASK, HW_USED);
}

static void on_interrupt(struct interrupt_frame *f)
{
    (void)f;
    struct card *c = &card;
    uint64_t flags = spin_lock(&c->lock);
    c->signal = 1;
    c->interrupts++;
    wake_one(&c->waiting);
    spin_unlock(&c->lock, flags);
}

// La carte a seize lignes d'interruption MSI-X et un tableau qui dit, pour chaque
// cause, laquelle utiliser. On les envoie toutes sur la ligne 0, la seule que
// pci_set_interrupt_msix relie à un processeur. Renvoie 0 si la carte ne répond pas.
static int setup_interrupts(struct card *c)
{
    if (!hold_awake(c))
        return 0;
    prph_write(c, UREG_CHICK, UREG_CHICK_MSIX);
    let_sleep(c);

    write32(c, MSIX_FH_MASK, ~FH_QUEUE_0);
    write8(c, MSIX_RX_IVAR(0), 0 | IVAR_NO_AUTO_CLEAR);
    for (uint32_t bit = 16; bit < 32; bit++)
        if (FH_USED & 1u << bit) {
            write8(c, MSIX_IVAR(bit - 16), 0 | IVAR_NO_AUTO_CLEAR);
            clear_bits(c, MSIX_FH_MASK, 1u << bit);
        }
    for (uint32_t bit = 0; bit < 32; bit++)
        if (HW_USED & 1u << bit) {
            write8(c, MSIX_IVAR(bit + 16), 0 | IVAR_NO_AUTO_CLEAR);
            clear_bits(c, MSIX_HW_MASK, 1u << bit);
        }
    mask_interrupts(c);
    return 1;
}

// ── La réception ──
static uint8_t *rx_buffer(struct card *c, uint32_t id)
{
    return c->rx_buffers + (uint64_t)(id - 1) * PAGE_SIZE;
}

// Dit à la carte jusqu'où l'anneau des tampons vides est rempli. Elle ne veut
// que des multiples de 8.
static void rx_tell(struct card *c)
{
    uint32_t rounded = c->rx_write & ~7u;
    if (rounded == c->rx_written)
        return;
    c->rx_written = rounded;
    write32(c, HBUS_WRPTR, rounded | WRPTR_RX_QUEUE(0));
}

static void rx_give(struct card *c, uint32_t id)
{
    c->rx_free[c->rx_write] = (struct rx_free){
        .id = (uint16_t)id, .address = virt_to_phys(rx_buffer(c, id)),
    };
    c->rx_write = (c->rx_write + 1) % RX_RING_SIZE;
}

// Donne tous les tampons, une fois que le programme en ROM a lu la fiche
static void rx_stock(struct card *c)
{
    for (uint32_t id = 1; id < RX_RING_SIZE; id++)
        rx_give(c, id);
    rx_tell(c);
    c->rx_stocked = 1;
}

static void handle_message(struct card *c, const uint8_t *buffer)
{
    const struct rx_packet *p = (const struct rx_packet *)buffer;
    if (p->length_and_flags == RX_FRAME_INVALID)
        return;
    // La taille compte les 4 octets de commande, groupe et numéro
    uint32_t length = p->length_and_flags & RX_LENGTH_MASK;
    if (length < 4 || length > PAGE_SIZE - 4)
        return;
    uint32_t size = length - 4;
    if (p->group == GROUP_LEGACY && p->command == COMMAND_ALIVE) {
        memcpy(&c->alive, p->data, size < sizeof(c->alive) ? size : sizeof(c->alive));
        c->alive_size = size;
        c->alive_received = 1;
        c->alive_ms = clock_us() / 1000;
    } else if (c->messages < MAX_NOTED) {
        c->noted[c->messages].group = p->group;
        c->noted[c->messages].command = p->command;
        c->noted[c->messages].size = size;
    }
    c->messages++;
}

static void receive(struct card *c)
{
    uint32_t closed = *c->rx_closed % RX_RING_SIZE;
    while (c->rx_read != closed) {
        struct rx_used used = c->rx_used[c->rx_read];
        c->rx_read = (c->rx_read + 1) % RX_RING_SIZE;
        if (!used.id || used.id >= RX_RING_SIZE) {
            c->bad_ids++;
            continue;
        }
        // Un message trop grand pour un tampon continue dans les suivants : on
        // ne sait pas encore les recoller, on les ignore
        int more = used.flags & RX_USED_FRAGMENTED;
        if (more || c->rx_fragment)
            c->rx_fragment = more;
        else
            handle_message(c, rx_buffer(c, used.id));
        rx_give(c, used.id);        // le tampon est de nouveau vide
    }
    rx_tell(c);
}

// Regarde ce que la carte signale, qu'une interruption soit arrivée ou non : les
// causes restent dans leurs registres tant qu'on ne les efface pas
static void service(struct card *c)
{
    uint32_t fh = read32(c, MSIX_FH_CAUSES), hw = read32(c, MSIX_HW_CAUSES);
    if (fh == 0xFFFFFFFF && hw == 0xFFFFFFFF)   // la carte ne répond plus
        return;
    write32(c, MSIX_FH_CAUSES, fh);
    write32(c, MSIX_HW_CAUSES, hw);
    c->fh_seen |= fh;
    c->hw_seen |= hw;
    if (hw & HW_ALIVE && !c->rx_stocked) {
        c->rom_alive_ms = clock_us() / 1000;
        rx_stock(c);
    }
    if (c->rx_stocked)
        receive(c);
    // La carte ferme la ligne en interrompant : on la rouvre
    write32(c, MSIX_AUTOMASK, 1u << 0);
}

// ── Préparer la mémoire et lancer ──
static const char *prepare_rings(struct card *c)
{
    c->rx_free = shared_pages(c, pages_for(RX_RING_SIZE * sizeof(struct rx_free)));
    c->rx_used = shared_pages(c, pages_for(RX_RING_SIZE * sizeof(struct rx_used)));
    c->rx_closed = shared_pages(c, 1);
    c->rx_buffers = shared_pages(c, RX_RING_SIZE);
    if (!c->rx_free || !c->rx_used || !c->rx_closed || !c->rx_buffers)
        return "out of memory for the receive buffers";
    c->rx_read = c->rx_write = c->rx_written = 0;
    c->rx_stocked = c->rx_fragment = 0;
    return 0;
}

// Recopie le microcode en mémoire partagée et remplit la fiche
static const char *prepare_context(struct card *c, const struct firmware *f)
{
    void *commands = shared_pages(c, pages_for(COMMAND_RING_SIZE * TFD_SIZE));
    c->scratch = shared_pages(c, pages_for(sizeof(*c->scratch)));
    c->info = shared_pages(c, 1);
    c->context = shared_pages(c, 1);
    uint8_t *loader = shared_pages(c, pages_for(f->loader_size));
    if (!commands || !c->scratch || !c->info || !c->context || !loader)
        return "out of memory for the context";
    memcpy(loader, f->loader, f->loader_size);
    c->loader = virt_to_phys(loader);

    // Chaque morceau commence sur une page, dans un seul grand bloc
    uint64_t pages = 0;
    for (int part = 0; part < FIRMWARE_PARTS; part++)
        for (int i = 0; i < f->counts[part]; i++)
            pages += pages_for(f->sections[part][i].size);
    uint8_t *copy = shared_pages(c, pages);
    if (!copy)
        return "out of memory for the firmware";
    struct prph_scratch *s = c->scratch;
    for (int part = 0; part < FIRMWARE_PARTS; part++)
        for (int i = 0; i < f->counts[part]; i++) {
            const struct firmware_section *section = &f->sections[part][i];
            memcpy(copy, section->data, section->size);
            if (part == FIRMWARE_LMAC)
                s->lmac[i] = virt_to_phys(copy);
            else if (part == FIRMWARE_UMAC)
                s->umac[i] = virt_to_phys(copy);
            else
                s->paging[i] = virt_to_phys(copy);
            copy += pages_for(section->size) * PAGE_SIZE;
        }

    s->mac_id = (uint16_t)c->hw_rev;
    s->size = sizeof(*s) / 4;
    s->control_flags = SCRATCH_RB_SIZE_4K | SCRATCH_MTR_MODE | SCRATCH_MTR_FORMAT_256B;
    s->free_ring = virt_to_phys(c->rx_free);

    struct context_info *x = c->context;
    uint64_t info = virt_to_phys((void *)c->info);
    x->prph_info = info;
    x->prph_scratch = virt_to_phys(s);
    x->prph_scratch_size = PRPH_SCRATCH_SIZE_NO_FSEQ;
    x->rx_closed_index = virt_to_phys((void *)c->rx_closed);
    // La carte écrit dans ces deux tableaux même si on ne s'en sert pas : la
    // seconde moitié de la page de prph_info leur sert de poubelle
    x->tx_tail_index = info + PAGE_SIZE / 2;
    x->rx_tail_index = info + 3 * PAGE_SIZE / 4;
    x->command_ring = virt_to_phys(commands);
    x->used_ring = virt_to_phys((void *)c->rx_used);
    x->command_ring_size = 7 - 3;       // log2(COMMAND_RING_SIZE) - 3
    x->used_ring_size = 9;              // log2(RX_RING_SIZE)
    return 0;
}
_Static_assert(COMMAND_RING_SIZE == 1 << 7 && RX_RING_SIZE == 1 << 9, "iwlwifi: ring sizes");

static void launch(struct card *c, const struct firmware *f)
{
    // Seules causes ouvertes pendant le chargement : « fiche lue » et les anneaux
    write32(c, MSIX_HW_MASK, ~HW_ALIVE);
    write32(c, MSIX_FH_MASK, ~FH_USED);
    write64(c, CSR_CTXT_INFO_ADDR, virt_to_phys(c->context));
    write64(c, CSR_IML_DATA_ADDR, c->loader);
    write32(c, CSR_IML_SIZE, f->loader_size);
    set_bits(c, CSR_HW_IF_CONFIG, HW_IF_BOOT_ENABLE);
    write32(c, CSR_FUNC_SCRATCH, FUNC_SCRATCH_INIT);
    set_bits(c, CSR_GP_CNTRL, GP_ROM_START);
}

// Attend le message « alive », une erreur, ou la fin du délai
static void wait_alive(struct card *c)
{
    uint64_t start = clock_us() / 1000;
    for (;;) {
        uint64_t ms = clock_us() / 1000 - start;
        if (c->alive_received || c->hw_seen & HW_ERRORS || c->fh_seen & FH_ERROR
            || ms >= ALIVE_WAIT_MS)
            break;
        // Sans nouvelle du programme en ROM, on donne quand même les tampons
        if (!c->rx_stocked && ms >= STOCK_ANYWAY_MS) {
            c->stocked_anyway = 1;
            rx_stock(c);
        }
        uint64_t flags = spin_lock(&c->lock);
        if (!c->signal)
            wait_on_ms(&c->waiting, &c->lock, 5);
        c->signal = 0;
        spin_unlock(&c->lock, flags);
        service(c);
    }
}

// Arrête la carte : elle ne touche plus à notre mémoire, qu'on peut alors rendre
static void stop(struct card *c)
{
    mask_interrupts(c);
    set_bits(c, CSR_GP_CNTRL, GP_BUS_MASTER_OFF);   // ne plus lire ni écrire la mémoire
    wait_bits(c, CSR_GP_CNTRL, GP_BUS_MASTER_IS_OFF, GP_BUS_MASTER_IS_OFF, 100);
    thread_sleep_ms(15);
    reset(c);
    clear_bits(c, CSR_GP_CNTRL, GP_MAC_INIT);
    free_shared(c);
}

// ── Ce qu'on affiche ──
static void print_state(struct card *c)
{
    kprintf("  wifi: GP_CNTRL %08x, IPC_STATE %08x, FUNC_SCRATCH %08x, CSR_INT %08x\n",
            read32(c, CSR_GP_CNTRL), read32(c, CSR_IPC_STATE), read32(c, CSR_FUNC_SCRATCH),
            read32(c, CSR_INT));
    kprintf("  wifi: causes seen FH %08x HW %08x, masks FH %08x HW %08x, CPU interrupts %d\n",
            c->fh_seen, c->hw_seen, read32(c, MSIX_FH_MASK), read32(c, MSIX_HW_MASK),
            c->interrupts);
    if (c->info)
        kprintf("  wifi: boot stage %08x, IPC status %08x, closed index %u, read %u, "
                "messages %d, bad ids %d\n", c->info->boot_stage, c->info->ipc_status,
                (unsigned)*c->rx_closed, c->rx_read, c->messages, c->bad_ids);
    if (hold_awake(c)) {
        kprintf("  wifi: secure boot CPU1 %08x CPU2 %08x, FSEQ error %08x\n",
                prph_read(c, UMAG_SB_CPU_1_STATUS), prph_read(c, UMAG_SB_CPU_2_STATUS),
                prph_read(c, FSEQ_ERROR_CODE));
        let_sleep(c);
    } else {
        kprintf("  wifi: the card does not wake up any more\n");
    }
}

static void print_messages(struct card *c)
{
    int shown = c->messages < MAX_NOTED ? c->messages : MAX_NOTED;
    for (int i = 0; i < shown; i++)
        if (c->noted[i].size || c->noted[i].command)
            kprintf("  wifi: message group %02x command %02x, %u bytes\n", c->noted[i].group,
                    c->noted[i].command, c->noted[i].size);
}

// L'adresse MAC est dans deux paires de registres : celle du fabricant du PC,
// s'il en a choisi une, sinon celle d'Intel. Les octets y sont à l'envers.
static int mac_from(uint32_t low, uint32_t high, uint8_t mac[6])
{
    mac[0] = (uint8_t)(low >> 24);
    mac[1] = (uint8_t)(low >> 16);
    mac[2] = (uint8_t)(low >> 8);
    mac[3] = (uint8_t)low;
    mac[4] = (uint8_t)(high >> 8);
    mac[5] = (uint8_t)high;
    int zero = 1, ones = 1;
    for (int i = 0; i < 6; i++) {
        zero &= mac[i] == 0x00;
        ones &= mac[i] == 0xFF;
    }
    return !zero && !ones && !(mac[0] & 1);     // bit 0 : adresse de groupe
}

static char step_letter(uint32_t step)
{
    return step < 26 ? (char)('a' + step) : '?';
}

// ── Le démarrage ──
static const char *start_card(struct card *c)
{
    // 1. Trouver ses registres
    pci_enable(&c->pci);
    uint64_t address = pci_registers(&c->pci, 0);
    if (!address)
        return "the firmware gave it no address";
    c->registers = vmm_map_device(address, REGISTERS_SIZE);
    c->hw_rev = read32(c, CSR_HW_REV);
    if (c->hw_rev == 0xFFFFFFFF)
        return "its registers do not answer";
    write32(c, CSR_INT_MASK, 0);                // aucune interruption à l'ancienne
    write32(c, CSR_INT, 0xFFFFFFFF);
    write32(c, CSR_FH_INT_STATUS, 0xFFFFFFFF);
    // Sans interruption, on viendra voir la carte toutes les 5 ms : voir wait_alive
    int interrupt = pci_set_interrupt_msix(&c->pci, VECTOR_WIFI, on_interrupt);

    uint8_t mac[6];
    // Avant wake() : le second registre du fabricant est aussi CSR_GIO
    if (!mac_from(read32(c, CSR_MAC_ADDR0_STRAP), read32(c, CSR_MAC_ADDR1_STRAP), mac))
        mac_from(read32(c, CSR_MAC_ADDR0_OTP), read32(c, CSR_MAC_ADDR1_OTP), mac);

    // 2. La prendre et la réveiller, pour lire qui elle est
    if (!own(c))
        return "could not take the card from the management engine";
    if (!activate(c))
        return "the card does not wake up";
    if (!hold_awake(c))
        return "the card does not stay awake";
    prph_write(c, WFPM_CTRL, prph_read(c, WFPM_CTRL) | WFPM_MAC_OWNER);
    uint32_t radio = prph_read(c, SD_REG_VER), chip = prph_read(c, CNVI_AUX_MISC_CHIP);
    uint32_t otp = prph_read(c, WFPM_OTP_CFG1);
    let_sleep(c);
    c->rf_id = read32(c, CSR_HW_RF_ID);

    kprintf("  wifi: revision 0x%x, radio 0x%x, chip id 0x%x, radio id 0x%x, otp 0x%x\n",
            c->hw_rev, c->rf_id, chip, radio, otp);
    kprintf("  wifi: MAC address %02x:%02x:%02x:%02x:%02x:%02x, radio switch %s\n", mac[0],
            mac[1], mac[2], mac[3], mac[4], mac[5],
            read32(c, CSR_GP_CNTRL) & GP_RF_KILL_OFF ? "on" : "OFF (rfkill)");
    if (HW_REV_TYPE(c->hw_rev) != HW_REV_TYPE_GL || RF_ID_TYPE(c->rf_id) != RF_ID_TYPE_FM)
        return "not a BE200 (expected revision 0x47x and radio 0x112xxx)";

    // 3. Lire le microcode qui va avec cette révision
    static struct firmware firmware;            // trop gros pour la pile
    char path[96];
    format_text(path, sizeof(path), FIRMWARE_FOLDER "iwlwifi-gl-%c0-fm-%c0-c101.ucode",
                step_letter(HW_REV_STEP(c->hw_rev)), step_letter(RF_ID_STEP(c->rf_id)));
    const char *problem = firmware_read(&firmware, path);
    if (problem) {
        kprintf("  wifi: %s: %s\n", path, problem);
        return "no firmware file";
    }
    kprintf("  wifi: firmware %u.%08x, %lu bytes, %d + %d + %d sections\n", firmware.major,
            firmware.minor, firmware.size, firmware.counts[FIRMWARE_LMAC],
            firmware.counts[FIRMWARE_UMAC], firmware.counts[FIRMWARE_PAGING]);

    // 4. Repartir de zéro, puis régler les interruptions
    problem = !own(c) ? "could not take the card before the reset" : 0;
    if (!problem) {
        reset(c);
        problem = !own(c) ? "could not take the card after the reset"
                : !wake(c) ? "the card does not wake up after the reset"
                : !setup_interrupts(c) ? "the card does not stay awake after the reset" : 0;
    }
    if (!problem && !own(c))
        problem = "could not take the card before loading";
    if (!problem) {
        write32(c, CSR_INT, 0xFFFFFFFF);
        write32(c, CSR_UCODE_DRV_GP1_CLR, GP1_RFKILL);
        write32(c, CSR_UCODE_DRV_GP1_CLR, GP1_CMD_BLOCKED);
        write32(c, CSR_INT, 0xFFFFFFFF);
        if (!wake(c))
            problem = "the card does not wake up before loading";
    }

    // 5. Préparer la mémoire et lancer
    if (!problem) {
        write8(c, CSR_INT_COALESCING, INT_COALESCING_DEFAULT);
        problem = prepare_rings(c);
    }
    if (!problem) {
        set_bits(c, CSR_MAC_SHADOW_CTRL, SHADOW_CTRL_VALUE);
        problem = prepare_context(c, &firmware);
    }
    uint64_t launched = 0;
    if (!problem) {
        launched = clock_us() / 1000;
        launch(c, &firmware);
    }
    uint32_t loader_size = firmware.loader_size;
    firmware_free(&firmware);                   // tout est recopié
    if (problem) {
        stop(c);
        return problem;
    }
    kprintf("  wifi: loading (image loader %u bytes, interrupt %s)...\n", loader_size,
            interrupt ? "MSI-X" : "not available, polling");

    // 6. Attendre « alive »
    wait_alive(c);
    print_messages(c);
    if (c->stocked_anyway)
        kprintf("  wifi: no sign from the ROM after %d ms, buffers given anyway\n",
                STOCK_ANYWAY_MS);
    if (!c->alive_received) {
        problem = c->hw_seen & HW_ERRORS || c->fh_seen & FH_ERROR
                ? "the card reported an error while loading" : "no answer from the firmware";
    } else {
        const struct alive *a = &c->alive;
        kprintf("  wifi: alive after %lu ms (ROM after %lu ms): status 0x%x, flags 0x%x, "
                "%u bytes\n", c->alive_ms - launched,
                c->rom_alive_ms ? c->rom_alive_ms - launched : 0, a->status, a->flags,
                c->alive_size);
        kprintf("  wifi: LMAC %u.%u type %u.%u, UMAC %u.%08x, SKU %08x %08x %08x\n",
                a->lmac[0].major, a->lmac[0].minor, a->lmac[0].type, a->lmac[0].subtype,
                a->umac_major, a->umac_minor, a->sku[0], a->sku[1], a->sku[2]);
        if (c->alive_size < sizeof(*a))
            problem = "alive message too short";
        else if (a->status != ALIVE_STATUS_OK)
            problem = "the firmware says it is not valid";
    }
    if (problem) {
        print_state(c);
        stop(c);
        return problem;
    }
    // Personne n'écoute encore la suite : le thread du pilote viendra avec la
    // recherche des réseaux. Le microcode, lui, continue de tourner.
    mask_interrupts(c);
    return 0;
}

static void found(const struct pci_device *d)
{
    if (d->vendor != PCI_VENDOR_INTEL || d->device != PCI_DEVICE_BE200 || card_found)
        return;
    card.pci = *d;
    card_found = 1;
}

// make test-wifi-firmware : sans carte, sous QEMU, on peut au moins vérifier que
// le fichier est sur le disque, qu'on sait le lire et le découper
static void firmware_test(void)
{
    static struct firmware firmware;
    const char *path = FIRMWARE_FOLDER "iwlwifi-gl-c0-fm-c0-c101.ucode";
    const char *problem = firmware_read(&firmware, path);
    if (!problem) {
        // La somme de tous les octets des morceaux : la cible du test la compare à
        // celle que Linux calcule sur le même fichier
        uint64_t bytes = 0, sum = 0;
        for (int part = 0; part < FIRMWARE_PARTS; part++)
            for (int i = 0; i < firmware.counts[part]; i++) {
                const struct firmware_section *s = &firmware.sections[part][i];
                bytes += s->size;
                for (uint32_t k = 0; k < s->size; k++)
                    sum += s->data[k];
            }
        for (uint32_t k = 0; k < firmware.loader_size; k++)
            sum += firmware.loader[k];
        kprintf("  wifi: firmware %u.%08x, %d + %d + %d sections, %lu bytes, loader %u bytes\n",
                firmware.major, firmware.minor, firmware.counts[FIRMWARE_LMAC],
                firmware.counts[FIRMWARE_UMAC], firmware.counts[FIRMWARE_PAGING], bytes,
                firmware.loader_size);
        kprintf("wifi firmware test passed, sum %lu\n", sum);
        firmware_free(&firmware);
    } else {
        kprintf("  wifi: %s: %s\nwifi firmware test FAILED\n", path, problem);
    }
}

int iwlwifi_init(void)
{
    char option[4];
    if (fw_cfg_read("opt/denyx/wifitest", option, sizeof(option)))
        firmware_test();
    pci_scan(found);
    if (!card_found)
        return 0;
    struct card *c = &card;
    uint32_t subsystem = pci_config_read(&c->pci, PCI_REG_SUBSYSTEM);
    kprintf("  wifi %02x:%02x.%d: Intel Wi-Fi 7 BE200 (%04x:%04x, subsystem %04x:%04x, rev %02x)\n",
            c->pci.bus, c->pci.slot, c->pci.function, c->pci.vendor, c->pci.device,
            subsystem & 0xFFFF, subsystem >> 16,
            pci_config_read(&c->pci, PCI_REG_REVISION) & 0xFF);
    const char *problem = start_card(c);
    if (problem) {
        kprintf("  wifi: NOT WORKING, %s\n", problem);
        return 0;
    }
    kprintf("  wifi: FIRMWARE RUNNING (no scan yet: next step)\n");
    return 1;
}
