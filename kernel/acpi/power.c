// kernel/acpi/power.c : éteindre et redémarrer le PC
//
// Le PC s'éteint quand on écrit un nombre dans un registre de la carte mère. La
// table FADT donne l'adresse de ce registre. Le nombre, lui, change d'un PC à
// l'autre : il est dans un objet nommé _S5 (« état de sommeil n° 5 », l'arrêt), au
// milieu du programme que le firmware fournit dans les tables DSDT et SSDT.
//
// Ce programme est écrit en AML, un langage qu'il faudrait savoir exécuter. Mais _S5
// est presque toujours une simple liste de nombres, dont la forme se reconnaît : on
// la cherche donc octet par octet. Un PC qui demande plus (fonction _PTS) peut
// refuser de s'éteindre ainsi.
#include "acpi/power.h"
#include "acpi/acpi.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"
#include "drivers/clock.h"
#include "fs/errors.h"
#include "fs/ext2.h"
#include "console/console.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/vmm.h"

// Positions dans la FADT
enum {
    SMI_COMMAND = 48, ACPI_ENABLE = 52, EVENT_A = 56, EVENT_B = 60, CONTROL_A = 64,
    CONTROL_B = 68, GPE0 = 80, GPE1 = 84, EVENT_LENGTH = 88, GPE0_LENGTH = 92,
    GPE1_LENGTH = 93, FLAGS = 112, RESET_REGISTER = 116, RESET_VALUE = 128,
    X_CONTROL_A = 172, X_CONTROL_B = 184, SLEEP_CONTROL = 244, SLEEP_STATUS = 256,
};
#define HAS_RESET       (1u << 10)
#define REDUCED         (1u << 20)      // PC sans les anciens registres

// Le registre de contrôle
#define ACPI_ON         0x0001
#define SLEEP_TYPE(n)   ((uint16_t)((n) << 10))
#define SLEEP_NOW       0x2000

static const uint8_t *fadt;
static uint32_t fadt_length;

static void find_fadt(void)
{
    fadt = acpi_find("FACP");
    fadt_length = fadt ? ((const struct acpi_header *)fadt)->length : 0;
}

static uint64_t field(uint32_t at, uint32_t size)       // 0 si la table est trop courte
{
    uint64_t v = 0;
    if (at + size <= fadt_length)
        memcpy(&v, fadt + at, size);
    return v;
}

// ── Les registres ──
// Une « adresse générique » : où (mémoire, port, PCI), sa taille, puis l'adresse
enum { IN_MEMORY = 0, ON_PORT = 1, IN_PCI = 2 };

static int write_generic(uint32_t at, uint8_t value)
{
    uint64_t address = field(at + 4, 8);
    switch (field(at, 1)) {
    case IN_MEMORY:
        if (!address)
            return 0;
        *(volatile uint8_t *)vmm_map_physical(address, 1) = value;
        return 1;
    case ON_PORT:
        if (!address || address > 0xFFFF)
            return 0;
        outb((uint16_t)address, value);
        return 1;
    case IN_PCI:                        // sur le bus 0 : périphérique, fonction, case
        outl(0xCF8, 0x80000000u | (uint32_t)(address >> 32 & 31) << 11
                    | (uint32_t)(address >> 16 & 7) << 8 | (uint32_t)(address & 0xFC));
        outb((uint16_t)(0xCFC + (address & 3)), value);
        return 1;
    }
    return 0;
}

// Le port d'un registre de contrôle, ou 0
static uint16_t control_port(uint32_t at, uint32_t extended_at)
{
    uint64_t port = field(at, 4);
    if (!port && field(extended_at, 1) == ON_PORT)
        port = field(extended_at + 4, 8);
    return port <= 0xFFFF ? (uint16_t)port : 0;
}

// ── _S5 ──
// Les octets d'AML qui nous intéressent
enum { ZERO = 0x00, ONE = 0x01, NAME_OBJECT = 0x08, BYTE = 0x0A, WORD = 0x0B, DWORD = 0x0C,
       PACKAGE = 0x12, ONES = 0xFF };

// Lit un nombre et avance. Renvoie -1 si ce n'en est pas un.
static int read_number(const uint8_t **p, const uint8_t *end)
{
    if (*p >= end)
        return -1;
    uint8_t kind = *(*p)++;
    if (kind == ZERO || kind == ONE)
        return kind;
    if (kind == ONES)
        return 0xFF;
    int size = kind == BYTE ? 1 : kind == WORD ? 2 : kind == DWORD ? 4 : 0;
    if (!size || end - *p < size)
        return -1;
    int value = **p;
    *p += size;
    return value;
}

// Forme attendue : NAME_OBJECT "_S5_" PACKAGE longueur nombre-d'éléments a b ...
static int search(const struct acpi_header *t, uint8_t types[2])
{
    const uint8_t *start = (const uint8_t *)(t + 1), *end = (const uint8_t *)t + t->length;
    for (const uint8_t *p = start + 1; p + 8 < end; p++) {
        if (p[0] != '_' || p[1] != 'S' || p[2] != '5' || p[3] != '_' || p[4] != PACKAGE)
            continue;
        if (p[-1] != NAME_OBJECT && !(p[-1] == '\\' && p - 1 > start && p[-2] == NAME_OBJECT))
            continue;
        // Les deux bits du haut disent combien d'octets suivent dans la longueur
        const uint8_t *q = p + 5;
        q += 1 + (*q >> 6);
        if (q >= end)
            continue;
        int count = *q++, a = read_number(&q, end), b = count > 1 ? read_number(&q, end) : a;
        if (count < 1 || a < 0 || a > 7 || b > 7)
            continue;
        types[0] = (uint8_t)a;
        types[1] = (uint8_t)(b < 0 ? a : b);
        return 1;
    }
    return 0;
}

static int find_s5(uint8_t types[2])
{
    const struct acpi_header *t = acpi_dsdt();
    if (t && search(t, types))
        return 1;
    for (int i = 0; (t = acpi_find_next("SSDT", i)); i++)
        if (search(t, types))
            return 1;
    return 0;
}

// ── Arrêter ──
// Après cela, plus rien d'autre ne tourne et les disques sont à jour
static void stop_everything(const char *why)
{
    kprint_show_console(console_current());     // que ce message se voie
    kprintf("%s\n", why);
    ext2_stop_all();
    interrupts_save();
    smp_stop_others();
    clock_wait_ms(20);
}

// Si l'ACPI n'est pas en service, les registres ne répondent pas encore
static void enable_acpi(uint16_t port)
{
    uint16_t command = (uint16_t)field(SMI_COMMAND, 4);
    if (inw(port) & ACPI_ON || !command || !field(ACPI_ENABLE, 1))
        return;
    outb(command, (uint8_t)field(ACPI_ENABLE, 1));
    for (int ms = 0; ms < 3000 && !(inw(port) & ACPI_ON); ms += 10)
        clock_wait_ms(10);
}

// Oublie ce qui pourrait rallumer le PC aussitôt. Chaque bloc a une moitié pour ce
// qui est arrivé, et une moitié pour ce qu'on veut recevoir.
static void forget_events(void)
{
    uint32_t half = (uint32_t)field(EVENT_LENGTH, 1) / 2;
    const uint32_t events[] = { EVENT_A, EVENT_B };
    for (int i = 0; i < 2; i++) {
        uint16_t port = (uint16_t)field(events[i], 4);
        if (port && half >= 2) {
            outw((uint16_t)(port + half), 0);
            outw(port, 0xFFFF);         // écrire 1 efface
        }
    }
    const struct { uint32_t port, length; } blocks[] = { { GPE0, GPE0_LENGTH },
                                                         { GPE1, GPE1_LENGTH } };
    for (int i = 0; i < 2; i++) {
        uint16_t port = (uint16_t)field(blocks[i].port, 4);
        uint32_t n = (uint32_t)field(blocks[i].length, 1) / 2;
        for (uint32_t k = 0; port && k < n; k++) {
            outb((uint16_t)(port + n + k), 0);
            outb((uint16_t)(port + k), 0xFF);
        }
    }
}

int power_off(void)
{
    uint8_t types[2];
    find_fadt();
    uint16_t a = control_port(CONTROL_A, X_CONTROL_A);
    uint16_t b = control_port(CONTROL_B, X_CONTROL_B);
    int reduced = field(FLAGS, 4) & REDUCED && field(SLEEP_CONTROL + 4, 8) != 0;
    if (!fadt || (!a && !reduced) || !find_s5(types))
        return ERROR_INVALID;

    // Affiché avant : après, l'écran n'est plus à personne. Reste si ça échoue.
    stop_everything("Everything is on the disk. If the PC stays on, hold its power button.");
    if (reduced) {
        write_generic(SLEEP_STATUS, 0x80);
        write_generic(SLEEP_CONTROL, (uint8_t)(types[0] << 2 | 0x20));
    } else {
        enable_acpi(a);
        forget_events();
        uint16_t keep = (uint16_t)~(SLEEP_TYPE(7) | SLEEP_NOW);
        uint16_t value_a = (uint16_t)((inw(a) & keep) | SLEEP_TYPE(types[0]));
        uint16_t value_b = b ? (uint16_t)((inw(b) & keep) | SLEEP_TYPE(types[1])) : 0;
        outw(a, value_a);               // le type d'abord, puis l'ordre
        if (b)
            outw(b, value_b);
        outw(a, value_a | SLEEP_NOW);
        if (b)
            outw(b, value_b | SLEEP_NOW);
    }
    cpu_halt();
}

int power_reboot(void)
{
    find_fadt();
    stop_everything("Everything is on the disk. Restarting...");
    // Du plus propre au plus brutal : le premier qui marche suffit
    if (field(FLAGS, 4) & HAS_RESET && write_generic(RESET_REGISTER, (uint8_t)field(RESET_VALUE, 1)))
        clock_wait_ms(500);
    outb(0xCF9, 0x02);                  // le circuit de la carte mère
    clock_wait_ms(1);
    outb(0xCF9, 0x06);
    clock_wait_ms(500);
    outb(0x64, 0xFE);                   // le contrôleur du clavier PS/2
    clock_wait_ms(500);
    // Une faute sans personne pour la traiter : le processeur redémarre de lui-même
    const struct { uint16_t size; uint64_t address; } __attribute__((packed)) nothing = { 0, 0 };
    __asm__ volatile ("lidt %0; int3" : : "m"(nothing));
    cpu_halt();
}
