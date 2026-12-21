// kernel/init/crash_test.c : les plantages provoqués par make test-crash
#include "init/crash_test.h"
#include "arch/x86_64/smp.h"
#include "drivers/fw_cfg.h"
#include "lib/kprintf.h"
#include "sched/scheduler.h"

#include <stdint.h>

#define NOT_MAPPED    0x00007EAD00000000ull     // adresse valide, mais sans page
#define NOT_CANONICAL 0x8000000000000000ull     // adresse impossible

static volatile uint64_t null;                  // volatile : gcc ne doit pas deviner 0
static uint8_t in_data[16] = { 0xC3 };          // 0xC3 : l'instruction ret

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

// Chaque appel prend 1 Ko de pile. volatile : sans lui, gcc remarquerait que
// la fonction ne finit jamais, et supprimerait la pile ou les appels.
static volatile int forever = 1;
static int recurse(int depth)
{
    volatile uint8_t local[1024];
    local[depth % 1024] = 1;
    if (forever)
        depth += recurse(depth + 1);
    return depth + local[0];
}

static void overflow_on_cpu_1(void *argument)
{
    (void)argument;
    if (this_cpu()->number == 1)
        recurse(0);
}

static void print_dots(void *argument)
{
    (void)argument;
    for (;;)
        kprintf(".");
}

void crash_test(void)
{
    char what[16];
    if (!fw_cfg_read("opt/denyx/crash", what, sizeof(what)))
        return;
    kprintf("\ncrash test: %s\n", what);

    if (equal(what, "pf"))                      // page absente
        *(volatile uint64_t *)NOT_MAPPED = 1;
    else if (equal(what, "ro"))                 // écrire dans le code du noyau
        *(volatile uint8_t *)(uint64_t)crash_test = 0;
    else if (equal(what, "nx"))                 // exécuter des données
        ((void (*)(void))(uint64_t)in_data)();
    else if (equal(what, "gp"))                 // adresse impossible
        *(volatile uint64_t *)NOT_CANONICAL = 1;
    else if (equal(what, "de"))                 // division par zéro
        __asm__ volatile ("xor %%edx, %%edx; mov $1, %%eax; xor %%ecx, %%ecx; div %%ecx"
                          : : : "eax", "ecx", "edx");
    else if (equal(what, "ud"))                 // instruction invalide
        __asm__ volatile ("ud2");
    else if (equal(what, "df"))                 // pile inutilisable : le rapport
        __asm__ volatile ("mov %0, %%rsp; push $0"      // passe par la pile de
                          : : "r"(NOT_MAPPED));         // secours
    else if (equal(what, "null"))               // pointeur nul
        *(volatile uint64_t *)null = 1;
    else if (equal(what, "so"))                 // pile débordée
        recurse(0);
    else if (equal(what, "ap")) {               // pareil, sur un autre processeur
        if (cpu_online_count < 2)
            panic("this crash test needs 2 processors");
        thread_create("dots", print_dots, 0);   // il faudra l'arrêter
        smp_call_all(overflow_on_cpu_1, 0);
    }
    panic("crash test \"%s\" did not crash", what);
}
