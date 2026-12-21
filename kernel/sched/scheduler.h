// kernel/sched/scheduler.h : les threads du noyau
//
// Un thread est une fonction qui s'exécute avec sa propre pile, en même temps
// que les autres. L'ordonnanceur partage les processeurs entre eux.
#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>

#include "arch/x86_64/timer.h"
#include "sync/spinlock.h"

// Le temps donné à un thread avant le suivant : environ SLICE_MS, en un nombre
// entier de battements du timer (au moins un)
#define SLICE_MS    10
#define SLICE_TICKS (SLICE_MS * TIMER_HZ / 1000 > 0 ? SLICE_MS * TIMER_HZ / 1000 : 1)

enum thread_state {
    THREAD_READY,                   // attend un processeur, dans la file
    THREAD_RUNNING,
    THREAD_BLOCKED,                 // dort, ou attend un événement
    THREAD_DEAD,                    // terminé, pas encore effacé
};

struct thread {
    uint64_t rsp;                   // sommet de sa pile quand il est arrêté
    uint64_t stack_top;
    const char *name;
    uint32_t id;
    enum thread_state state;
    uint64_t wake_tick;             // quand le réveiller, 0 = jamais
    struct thread *next;            // dans la file où il se trouve
    struct thread_queue *queue;     // cette file, s'il y attend un événement
    struct thread *next_sleeper;    // dans la liste des dormeurs
    void (*function)(void *);
    void *argument;

    // Pour un thread qui exécute un programme (proc/process.c), sinon 0
    struct process *process;
    uint64_t space;                 // son espace d'adressage
    void *fpu;                      // où garder ses registres de calcul (512 octets)
    uint64_t ticks;                 // battements passés à l'exécuter
    int interruptible;              // son attente peut être abrégée
    int interrupted;                // il doit s'arrêter dès que possible
};

// Une file de threads. Vide, elle ne contient que des zéros.
struct thread_queue {
    struct thread *first, *last;
};

// Le code qui appelle sched_init devient le thread « main »
void sched_init(void);
// Sur chaque autre processeur : le code qui l'appelle devient son thread de repos
void sched_init_cpu(void);

// Lance un thread. Il se termine quand sa fonction se termine, et sa mémoire
// est alors rendue toute seule. `name` n'est pas copié.
void thread_create(const char *name, void (*function)(void *), void *argument);
// La même chose en deux temps, pour compléter le thread avant son départ. Renvoie
// 0 s'il n'y a plus de mémoire, alors que thread_create arrête le noyau.
struct thread *thread_prepare(const char *name, void (*function)(void *), void *argument);
void thread_launch(struct thread *t);
void thread_discard(struct thread *t);      // ou y renoncer
__attribute__((noreturn)) void thread_exit(void);
struct thread *thread_current(void);

void thread_yield(void);            // laisse la place aux autres
void thread_sleep_ms(uint32_t ms);  // dort au moins `ms` millisecondes

// Attendre un événement. `lock` protège la donnée qu'on surveille et doit être
// pris : wait_on le rend, endort le thread, et le reprend au réveil. Comme un
// autre thread a pu passer avant, on revérifie toujours la condition :
//
//   uint64_t flags = spin_lock(&lock);
//   while (buffer_empty)
//       wait_on(&queue, &lock);
//   ...
//   spin_unlock(&lock, flags);
void wait_on(struct thread_queue *q, struct spinlock *lock);
// Même chose, mais le thread se réveille aussi tout seul après `ms` millisecondes
void wait_on_ms(struct thread_queue *q, struct spinlock *lock, uint32_t ms);

// Ces trois-là s'arrêtent aussi quand thread_interrupt est appelé, et renvoient
// alors ERROR_INTERRUPTED au lieu de 0. À utiliser quand l'attente peut durer
// toujours : sinon, on ne pourrait pas arrêter le programme.
int wait_or_interrupt(struct thread_queue *q, struct spinlock *lock);
int wait_or_interrupt_ms(struct thread_queue *q, struct spinlock *lock, uint32_t ms);
int sleep_or_interrupt(uint32_t ms);
void thread_interrupt(struct thread *t);

// Réveille un thread, ou tous. Utilisable dans une interruption.
void wake_one(struct thread_queue *q);
void wake_all(struct thread_queue *q);

// Appelées par le timer, et à la fin de chaque interruption
void sched_tick(void);
void sched_after_interrupt(void);

#endif
