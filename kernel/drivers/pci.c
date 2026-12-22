// kernel/drivers/pci.c : le bus PCI
//
// Chaque périphérique PCI a 256 octets de « configuration » : qui il est, où
// sont ses registres, comment il interrompt. On les lit par deux ports : on
// écrit l'adresse voulue dans le premier, la donnée est alors dans le second.
// (Le PCI Express en a 4096, mais les 256 premiers nous suffisent.)
#include "drivers/pci.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"

#define PORT_ADDRESS    0xCF8
#define PORT_DATA       0xCFC

// Positions dans la configuration
#define REG_ID          0x00            // fabricant, modèle
#define REG_COMMAND     0x04            // ordres (16 bits), état (16 bits)
#define REG_CLASS       0x08
#define REG_HEADER      0x0C            // bit 23 : plusieurs fonctions
#define REG_BAR         0x10
#define REG_CAPABILITIES 0x34           // début de la liste des capacités

#define COMMAND_MEMORY  (1u << 1)       // ses registres répondent
#define COMMAND_MASTER  (1u << 2)       // il peut lire et écrire la mémoire
#define COMMAND_NO_INTX (1u << 10)      // pas d'interruption à l'ancienne
#define STATUS_LIST     (1u << 20)      // il a une liste de capacités

#define CAP_POWER       0x01
#define CAP_MSI         0x05
#define CAP_MSIX        0x11

// Écrire un numéro d'interruption à cette adresse interrompt un processeur
#define MSI_ADDRESS     0xFEE00000u

static struct spinlock lock;            // l'adresse et la donnée vont ensemble

static uint32_t config_address(const struct pci_device *d, int reg)
{
    return 1u << 31 | (uint32_t)d->bus << 16 | (uint32_t)d->slot << 11
         | (uint32_t)d->function << 8 | (uint32_t)(reg & 0xFC);
}

static uint32_t config_read(const struct pci_device *d, int reg)
{
    uint64_t flags = spin_lock(&lock);
    outl(PORT_ADDRESS, config_address(d, reg));
    uint32_t v = inl(PORT_DATA);
    spin_unlock(&lock, flags);
    return v;
}

static void config_write(const struct pci_device *d, int reg, uint32_t v)
{
    uint64_t flags = spin_lock(&lock);
    outl(PORT_ADDRESS, config_address(d, reg));
    outl(PORT_DATA, v);
    spin_unlock(&lock, flags);
}

void pci_scan(void (*found)(const struct pci_device *d))
{
    // On essaie toutes les adresses possibles. Une adresse vide donne 0xFFFF.
    for (int bus = 0; bus < 256; bus++)
        for (int slot = 0; slot < 32; slot++)
            for (int function = 0; function < 8; function++) {
                struct pci_device d = { .bus = (uint8_t)bus, .slot = (uint8_t)slot,
                                        .function = (uint8_t)function };
                uint32_t id = config_read(&d, REG_ID);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (function == 0)
                        break;          // pas de fonction 0 : emplacement vide
                    continue;
                }
                d.vendor = (uint16_t)id;
                d.device = (uint16_t)(id >> 16);
                d.class = config_read(&d, REG_CLASS) >> 8;
                found(&d);
                if (function == 0 && !(config_read(&d, REG_HEADER) & 1u << 23))
                    break;              // une seule fonction
            }
}

// Les capacités forment une liste : numéro, position de la suivante, contenu.
// Renvoie sa position, ou 0.
static int find_capability(const struct pci_device *d, int wanted)
{
    if (!(config_read(d, REG_COMMAND) & STATUS_LIST))
        return 0;
    int at = config_read(d, REG_CAPABILITIES) & 0xFC;
    for (int i = 0; at && i < 48; i++) {
        uint32_t v = config_read(d, at);
        if ((int)(v & 0xFF) == wanted)
            return at;
        at = v >> 8 & 0xFC;
    }
    return 0;
}

void pci_enable(const struct pci_device *d)
{
    int power = find_capability(d, CAP_POWER);
    if (power) {
        uint32_t v = config_read(d, power + 4);
        if (v & 3) {                    // 0 = en marche, 1 à 3 = en veille
            config_write(d, power + 4, v & ~3u & ~(1u << 15));
            thread_sleep_ms(20);
        }
    }
    // Les 16 bits du haut sont l'état : y écrire 1 efface, donc on écrit 0
    uint32_t command = config_read(d, REG_COMMAND) & 0xFFFF;
    config_write(d, REG_COMMAND, command | COMMAND_MEMORY | COMMAND_MASTER | COMMAND_NO_INTX);
}

uint64_t pci_registers(const struct pci_device *d, int n)
{
    uint32_t low = config_read(d, REG_BAR + 4 * n);
    if (low & 1)                        // des ports, pas de la mémoire
        return 0;
    uint64_t address = low & ~0xFu;
    if ((low >> 1 & 3) == 2)            // adresse sur 64 bits : la suite est après
        address |= (uint64_t)config_read(d, REG_BAR + 4 * n + 4) << 32;
    return address;
}

// Au lieu d'un fil vers l'I/O APIC, un périphérique moderne interrompt un
// processeur en écrivant à une adresse spéciale. On lui donne cette adresse et
// la valeur à y écrire, par l'un des deux mécanismes : MSI ou MSI-X.
//
// L'adresse qui interrompt le premier processeur, ou 0 si on ne peut pas la dire
static uint32_t interrupt_address(void)
{
    uint32_t cpu = cpus[0]->apic_id;
    if (cpu > 0xFF)                     // l'adresse n'a que 8 bits pour le dire
        return 0;
    return MSI_ADDRESS | cpu << 12;
}

static int set_msi(const struct pci_device *d, int vector, uint32_t address)
{
    int at = find_capability(d, CAP_MSI);
    if (!at)
        return 0;
    uint32_t control = config_read(d, at);
    int data = control & 1u << 23 ? at + 12 : at + 8;       // adresse sur 64 bits ?
    config_write(d, at + 4, address);
    if (data == at + 12)
        config_write(d, at + 8, 0);
    config_write(d, data, (config_read(d, data) & 0xFFFF0000) | (uint32_t)vector);
    // Bits 20 à 22 à 0 : une seule interruption ; bit 16 : en service
    config_write(d, at, (control & ~(7u << 20)) | 1u << 16);
    return 1;
}

// MSI-X : l'adresse et la valeur sont dans un tableau, dans les registres du
// périphérique. On remplit la première ligne ; les autres restent masquées.
static int set_msix(const struct pci_device *d, int vector, uint32_t address)
{
    int at = find_capability(d, CAP_MSIX);
    if (!at)
        return 0;
    uint32_t where = config_read(d, at + 4);
    uint64_t registers = pci_registers(d, where & 7);
    if (!registers)
        return 0;
    volatile uint32_t *table = vmm_map_device(registers + (where & ~7u), 16);
    uint32_t control = config_read(d, at);
    config_write(d, at, control | 3u << 30);            // en service, tout masqué
    table[0] = address;
    table[1] = 0;
    table[2] = (uint32_t)vector;
    table[3] = 0;                                       // cette ligne : pas masquée
    config_write(d, at, (control | 1u << 31) & ~(1u << 30));
    return 1;
}

int pci_set_interrupt(const struct pci_device *d, int vector, interrupt_handler handler)
{
    uint32_t address = interrupt_address();
    if (!address)
        return 0;
    interrupts_set_handler(vector, handler);
    return set_msi(d, vector, address) || set_msix(d, vector, address);
}

int pci_set_interrupt_msix(const struct pci_device *d, int vector, interrupt_handler handler)
{
    uint32_t address = interrupt_address();
    if (!address)
        return 0;
    interrupts_set_handler(vector, handler);
    return set_msix(d, vector, address);
}

uint32_t pci_config_read(const struct pci_device *d, int reg)
{
    return config_read(d, reg);
}
