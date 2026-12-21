// kernel/drivers/clock.c : l'horloge de référence
//
// Deux horloges donnent leur vitesse exacte :
//   HPET        compteur en mémoire, qui annonce sa période
//   timer ACPI  compteur lu sur un port, toujours à 3,579545 MHz
// Un PC peut ne pas avoir la première, parfois même aucune des deux.
#include "drivers/clock.h"
#include "acpi/acpi.h"
#include "arch/x86_64/cpu.h"
#include "lib/kprintf.h"
#include "lib/units.h"
#include "mm/vmm.h"

#define HPET_CAPABILITIES 0x00
#define HPET_CONFIG       0x10
#define HPET_COUNTER      0xF0
#define HPET_SIZE         0x400         // taille de ses registres
#define FEMTO_PER_SECOND  1000000000000000ull
#define HPET_PERIOD_MAX   100000000u        // 100 ns, limite de la norme
#define ACPI_TIMER_HZ     3579545

struct hpet_table {
    struct acpi_header header;
    uint32_t event_block;
    uint8_t address_space, bit_width, bit_offset, access_size;
    uint64_t address;
} __attribute__((packed));

// Début de la FADT, jusqu'au champ qui nous intéresse
struct fadt_table {
    struct acpi_header header;
    uint8_t skipped[40];
    uint32_t timer_port;            // position 76
} __attribute__((packed));
_Static_assert(sizeof(struct fadt_table) == 80, "fadt_table: wrong size");

static volatile uint8_t *hpet;
static uint16_t timer_port;
static uint64_t frequency;          // unités par seconde
static uint32_t mask;               // le compteur repart à 0 après mask

static uint32_t read_hpet(void)
{
    return *(volatile uint32_t *)(hpet + HPET_COUNTER);
}

static uint32_t read_acpi_timer(void)
{
    return inl(timer_port);
}

static uint32_t (*read_counter)(void);
static uint64_t cycles_per_us = 1, boot_cycles;

static uint64_t cycles(void)
{
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}

// Une horloge annoncée peut être arrêtée : on vérifie qu'elle avance
static int is_running(void)
{
    uint32_t start = read_counter() & mask;
    for (int i = 0; i < 100000; i++)
        if ((read_counter() & mask) != start)
            return 1;
    return 0;
}

static int try_hpet(void)
{
    const struct hpet_table *t = acpi_find("HPET");
    if (!t || t->header.length < sizeof(*t) || t->address_space != 0 || t->address == 0)
        return 0;
    hpet = vmm_map_physical(t->address, HPET_SIZE);
    uint32_t period = (uint32_t)(*(volatile uint64_t *)(hpet + HPET_CAPABILITIES) >> 32);
    if (period == 0 || period > HPET_PERIOD_MAX)    // en femtosecondes
        return 0;
    *(volatile uint64_t *)(hpet + HPET_CONFIG) |= 1;        // le faire avancer
    frequency = FEMTO_PER_SECOND / period;
    mask = 0xFFFFFFFF;
    read_counter = read_hpet;
    return is_running();
}

static int try_acpi_timer(void)
{
    const struct fadt_table *t = acpi_find("FACP");
    if (!t || t->header.length < sizeof(*t) || t->timer_port == 0 || t->timer_port > 0xFFFF)
        return 0;
    timer_port = (uint16_t)t->timer_port;
    frequency = ACPI_TIMER_HZ;
    mask = 0xFFFFFF;                // 24 bits sûrs, 32 sur certains PC
    read_counter = read_acpi_timer;
    return is_running();
}

int clock_init(void)
{
    const char *name;
    if (try_hpet())
        name = "HPET";
    else if (try_acpi_timer())
        name = "ACPI timer";
    else
        return 0;
    kprintf("  reference clock: %s, ", name);
    print_frequency(frequency);
    kprintf("\n");
    // Le compteur du processeur (TSC) avance à chaque cycle, et se lit d'une seule
    // instruction : on mesure sa vitesse une fois, et il sert ensuite de chronomètre
    uint64_t start = cycles();
    clock_wait_ms(20);
    cycles_per_us = (cycles() - start) / 20000;
    if (!cycles_per_us)
        cycles_per_us = 1;
    boot_cycles = start;
    return 1;
}

uint64_t clock_us(void)
{
    return (cycles() - boot_cycles) / cycles_per_us;
}

// On additionne les écarts entre deux lectures : c'est juste même quand le
// compteur repart à zéro pendant l'attente.
void clock_wait_ms(uint32_t ms)
{
    uint64_t target = frequency * ms / 1000, elapsed = 0;
    uint32_t last = read_counter() & mask;
    while (elapsed < target) {
        uint32_t now = read_counter() & mask;
        elapsed += (now - last) & mask;
        last = now;
    }
}
