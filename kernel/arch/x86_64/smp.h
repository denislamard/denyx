// kernel/arch/x86_64/smp.h : plusieurs processeurs (Symmetric MultiProcessing)
#ifndef SMP_H
#define SMP_H

#include <stdint.h>

#include "acpi/madt.h"
#include "arch/x86_64/gdt.h"

struct thread;

// Ce que chaque processeur possède en propre
struct cpu {
    struct cpu *self;               // doit rester en premier, voir this_cpu
    uint64_t user_rsp;              // ces deux-là servent à entry.asm, qui
    uint64_t kernel_rsp;            // connaît leur position : 8 et 16
    uint32_t number;                // le nôtre : 0, 1, 2... (0 = le BSP)
    uint32_t apic_id;               // celui du matériel, avec des trous
    int online;                     // réveillé et prêt
    uint64_t ticks;                 // battements de son timer
    // L'ordonnanceur (sched/scheduler.c)
    struct thread *current;         // ce qu'il exécute en ce moment
    struct thread *idle;            // ce qu'il exécute quand il n'a rien à faire
    int slice;                      // battements restants pour le thread
    int need_switch;                // changer de thread dès que possible

    uint64_t gdt[7];
    struct tss tss;
};

extern struct cpu *cpus[MAX_CPUS];  // par numéro, de 0 à cpu_online_count - 1
extern int cpu_online_count;

// Le processeur qui exécute ce code. Chacun a un registre GS différent, qui
// contient l'adresse de sa struct cpu : la même instruction donne donc une
// réponse différente sur chaque processeur.
static inline struct cpu *this_cpu(void)
{
    struct cpu *c;
    __asm__ volatile ("mov %%gs:0, %0" : "=r"(c));
    return c;
}

// Prépare le processeur de démarrage, tout au début du noyau
void smp_init_boot_cpu(void);

// Réveille les autres. Il faut la mémoire, l'APIC local, l'horloge de
// référence et le timer. Renvoie combien n'ont pas répondu.
int smp_start_others(void);

// Interrompt tous les processeurs pour leur faire exécuter une fonction, y
// compris celui-ci, et attend la fin. La fonction tourne dans une interruption :
// elle doit être courte et ne peut pas dormir. Pour un vrai travail, créer des
// threads. Les interruptions doivent être autorisées : deux processeurs qui
// s'appellent l'un l'autre doivent pouvoir se répondre.
void smp_call_all(void (*function)(void *), void *argument);

// Arrête tous les autres pour de bon, quand le noyau plante ou pour éteindre
void smp_stop_others(void);

#endif
