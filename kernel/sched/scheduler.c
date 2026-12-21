// kernel/sched/scheduler.c : l'ordonnanceur
//
// Les threads prêts attendent dans une seule file, commune à tous les
// processeurs. Chacun prend le premier, l'exécute pendant SLICE_MS, puis le
// remet à la fin et prend le suivant : c'est le tour de rôle (round-robin).
//
// Le timer interrompt le thread en cours : il n'a donc pas besoin de céder la
// place lui-même. On appelle cela la préemption.
//
// Un processeur sans travail exécute son thread de repos (« idle »), qui dort.
#include "sched/scheduler.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/smp.h"
#include "arch/x86_64/timer.h"
#include "fs/errors.h"
#include "arch/x86_64/user_mode.h"
#include "lib/kprintf.h"
#include "mm/heap.h"
#include "mm/vmm.h"

void switch_context(uint64_t *old_rsp, uint64_t new_rsp);       // switch.asm

// Protège tout ce qui suit, et l'état des threads. Il reste pris pendant un
// changement de thread : c'est le NOUVEAU thread qui le rend. Sans cela, un
// autre processeur pourrait reprendre l'ancien avant que sa pile soit à jour.
static struct spinlock lock;
static struct thread_queue ready;
static struct thread *sleepers;         // du premier à réveiller au dernier
static struct thread *dead;
static struct thread_queue reaper_queue;
static uint32_t next_id;

static void push(struct thread_queue *q, struct thread *t)
{
    t->next = 0;
    if (q->first)
        q->last->next = t;
    else
        q->first = t;
    q->last = t;
}

static struct thread *pop(struct thread_queue *q)
{
    struct thread *t = q->first;
    if (t)
        q->first = t->next;
    return t;
}

// Retire un thread du milieu d'une file
static void remove(struct thread_queue *q, struct thread *t)
{
    struct thread *before = 0;
    for (struct thread *x = q->first; x != t; x = x->next)
        before = x;
    if (before)
        before->next = t->next;
    else
        q->first = t->next;
    if (q->last == t)
        q->last = before;
}

// ── Les dormeurs ── (toujours avec le verrou)
static void add_sleeper(struct thread *t, uint32_t ms)
{
    // Arrondi vers le haut, plus un : le battement en cours est déjà entamé
    t->wake_tick = timer_ticks() + ((uint64_t)ms * TIMER_HZ + 999) / 1000 + 1;
    struct thread **place = &sleepers;
    while (*place && (*place)->wake_tick <= t->wake_tick)
        place = &(*place)->next_sleeper;
    t->next_sleeper = *place;
    *place = t;
}

static void remove_sleeper(struct thread *t)
{
    struct thread **place = &sleepers;
    while (*place != t)
        place = &(*place)->next_sleeper;
    *place = t->next_sleeper;
    t->wake_tick = 0;
}

// ── Choisir et changer de thread ── (toujours avec le verrou)

// Un processeur au repos dort jusqu'au prochain battement de son timer : on le
// réveille tout de suite par une interruption. Il cherchera du travail dans
// sched_after_interrupt.
static void kick_idle_cpu(void)
{
    for (int i = 0; i < cpu_online_count; i++) {
        struct cpu *c = cpus[i];
        if (c->current != c->idle || __atomic_load_n(&c->need_switch, __ATOMIC_RELAXED))
            continue;
        __atomic_store_n(&c->need_switch, 1, __ATOMIC_RELEASE);
        if (c != this_cpu())
            lapic_send_interrupt(c->apic_id, VECTOR_WAKE);
        return;
    }
}

static void make_ready(struct thread *t)
{
    if (t->wake_tick)                   // réveillé avant l'heure
        remove_sleeper(t);
    t->queue = 0;
    t->state = THREAD_READY;
    push(&ready, t);
    kick_idle_cpu();
}

// Ce qui change aussi quand les threads exécutent des programmes
static void load_program(struct cpu *cpu, struct thread *old, struct thread *new)
{
    // Le noyau ne touche pas aux registres de calcul (SSE) : ils ne changent que
    // d'un programme à l'autre
    if (old->fpu)
        fpu_save(old->fpu);
    if (new->fpu)
        fpu_restore(new->fpu);
    uint64_t space = new->space ? new->space : vmm_kernel_space();
    if (space != read_cr3())
        vmm_switch(space);
    // La pile à prendre en quittant le ring 3 : par interruption, par syscall
    cpu->tss.rsp[0] = cpu->kernel_rsp = new->stack_top;
}

static void switch_thread(void)
{
    struct cpu *cpu = this_cpu();
    struct thread *old = cpu->current;

    if (old->state == THREAD_RUNNING && old != cpu->idle) {
        old->state = THREAD_READY;
        push(&ready, old);
    }
    struct thread *new = pop(&ready);
    if (!new)
        new = cpu->idle;
    new->state = THREAD_RUNNING;
    cpu->current = new;
    cpu->slice = SLICE_TICKS;
    __atomic_store_n(&cpu->need_switch, 0, __ATOMIC_RELAXED);
    if (ready.first)
        kick_idle_cpu();
    if (new != old) {
        load_program(cpu, old, new);
        switch_context(&old->rsp, new->rsp);
    }
    // Ici, beaucoup de temps a pu passer, et on est peut-être sur un AUTRE
    // processeur : `cpu` ne vaut plus rien
}

// ── La vie d'un thread ──

// La première chose qu'exécute un nouveau thread, au retour de switch_context
static void thread_start(void)
{
    spin_unlock(&lock, RFLAGS_IF);      // pris par celui qui nous a lancé
    struct thread *t = thread_current();
    t->function(t->argument);
    thread_exit();
}

struct thread *thread_prepare(const char *name, void (*function)(void *), void *argument)
{
    struct thread *t = kmalloc(sizeof(*t));
    uint64_t top = t ? vmm_new_stack() : 0;
    if (!top) {
        kfree(t);
        return 0;
    }
    // La pile telle que switch_context l'aurait laissée : six registres, puis
    // l'adresse où revenir. Au-dessus, une fausse adresse de retour.
    uint64_t *stack = (uint64_t *)top;
    *--stack = 0;
    *--stack = (uint64_t)thread_start;
    for (int i = 0; i < 6; i++)
        *--stack = 0;
    *t = (struct thread){
        .rsp = (uint64_t)stack, .stack_top = top, .name = name,
        .id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED),
        .state = THREAD_BLOCKED, .function = function, .argument = argument,
    };
    return t;
}

void thread_create(const char *name, void (*function)(void *), void *argument)
{
    struct thread *t = thread_prepare(name, function, argument);
    if (!t)
        panic("out of memory for a thread");
    thread_launch(t);
}

void thread_launch(struct thread *t)
{
    uint64_t flags = spin_lock(&lock);
    make_ready(t);
    spin_unlock(&lock, flags);
}

void thread_discard(struct thread *t)
{
    vmm_free_stack(t->stack_top);
    kfree(t);
}

// Un thread ne peut pas effacer la pile sur laquelle il s'exécute : il laisse
// ce travail au thread « reaper ».
void thread_exit(void)
{
    spin_lock(&lock);
    struct thread *t = this_cpu()->current;
    t->state = THREAD_DEAD;
    t->next = dead;
    dead = t;
    struct thread *reaper = pop(&reaper_queue);
    if (reaper)
        make_ready(reaper);
    switch_thread();
    panic("a dead thread is running");
}

static void reaper(void *argument)
{
    (void)argument;
    for (;;) {
        uint64_t flags = spin_lock(&lock);
        while (!dead) {
            struct thread *me = this_cpu()->current;
            me->state = THREAD_BLOCKED;
            push(&reaper_queue, me);
            switch_thread();
        }
        struct thread *list = dead;
        dead = 0;
        spin_unlock(&lock, flags);

        while (list) {
            struct thread *t = list;
            list = t->next;
            thread_discard(t);
        }
    }
}

struct thread *thread_current(void)
{
    // Interruptions coupées : entre les deux lectures (quel processeur, puis
    // quel thread), on pourrait être déplacé sur un autre processeur
    uint64_t flags = interrupts_save();
    struct thread *t = this_cpu()->current;
    interrupts_restore(flags);
    return t;
}

// ── Céder la place, dormir, attendre ──
static void check_can_sleep(void)
{
    if (this_cpu()->current == this_cpu()->idle)
        panic("an idle thread or an early interrupt tries to sleep");
}

void thread_yield(void)
{
    uint64_t flags = spin_lock(&lock);
    switch_thread();
    spin_unlock(&lock, flags);
}

void thread_sleep_ms(uint32_t ms)
{
    uint64_t flags = spin_lock(&lock);
    check_can_sleep();
    struct thread *t = this_cpu()->current;
    add_sleeper(t, ms);
    t->state = THREAD_BLOCKED;
    switch_thread();
    spin_unlock(&lock, flags);
}

static int wait(struct thread_queue *q, struct spinlock *data_lock, int limited, uint32_t ms,
                int interruptible)
{
    // Prendre le verrou de l'ordonnanceur AVANT de rendre l'autre : un réveil
    // envoyé entre les deux doit attendre qu'on soit dans la file, sinon il
    // serait perdu. Les interruptions restent coupées, donc flags = 0.
    uint64_t flags = spin_lock(&lock);
    check_can_sleep();
    struct thread *t = this_cpu()->current;
    if (interruptible && t->interrupted) {
        spin_unlock(&lock, flags);
        return ERROR_INTERRUPTED;
    }
    t->interruptible = interruptible;
    t->state = THREAD_BLOCKED;
    push(q, t);
    t->queue = q;
    if (limited)
        add_sleeper(t, ms);
    spin_unlock(data_lock, 0);
    switch_thread();
    int result = interruptible && t->interrupted ? ERROR_INTERRUPTED : 0;
    t->interruptible = 0;
    spin_unlock(&lock, flags);
    spin_lock(data_lock);
    return result;
}

void wait_on(struct thread_queue *q, struct spinlock *data_lock)
{
    wait(q, data_lock, 0, 0, 0);
}

void wait_on_ms(struct thread_queue *q, struct spinlock *data_lock, uint32_t ms)
{
    wait(q, data_lock, 1, ms, 0);
}

int wait_or_interrupt(struct thread_queue *q, struct spinlock *data_lock)
{
    return wait(q, data_lock, 0, 0, 1);
}

int wait_or_interrupt_ms(struct thread_queue *q, struct spinlock *data_lock, uint32_t ms)
{
    return wait(q, data_lock, 1, ms, 1);
}

int sleep_or_interrupt(uint32_t ms)
{
    struct thread_queue nobody = { 0 };     // personne d'autre ne la connaît
    struct spinlock nothing = { 0 };
    uint64_t end = timer_ticks() + ((uint64_t)ms * TIMER_HZ + 999) / 1000, flags;
    int error = 0;
    flags = spin_lock(&nothing);
    while (!error && timer_ticks() < end)
        error = wait(&nobody, &nothing, 1, (uint32_t)((end - timer_ticks()) * 1000 / TIMER_HZ), 1);
    spin_unlock(&nothing, flags);
    return error;
}

void thread_interrupt(struct thread *t)
{
    uint64_t flags = spin_lock(&lock);
    t->interrupted = 1;
    if (t->state == THREAD_BLOCKED && t->interruptible) {
        remove(t->queue, t);
        make_ready(t);
    }
    spin_unlock(&lock, flags);
}

void wake_one(struct thread_queue *q)
{
    uint64_t flags = spin_lock(&lock);
    struct thread *t = pop(q);
    if (t)
        make_ready(t);
    spin_unlock(&lock, flags);
}

void wake_all(struct thread_queue *q)
{
    uint64_t flags = spin_lock(&lock);
    struct thread *t;
    while ((t = pop(q)))
        make_ready(t);
    spin_unlock(&lock, flags);
}

// ── Les interruptions ──
void sched_tick(void)
{
    struct cpu *cpu = this_cpu();
    if (!cpu->current)                  // avant sched_init
        return;
    // Tout le battement est compté à celui qu'il interrompt : c'est faux à chaque
    // fois, mais juste en moyenne
    __atomic_fetch_add(&cpu->current->ticks, 1, __ATOMIC_RELAXED);
    if (cpu->number == 0) {             // un seul processeur réveille les dormeurs
        uint64_t flags = spin_lock(&lock);
        while (sleepers && sleepers->wake_tick <= timer_ticks()) {
            struct thread *t = sleepers;
            if (t->queue)               // l'événement attendu n'est pas venu
                remove(t->queue, t);
            make_ready(t);
        }
        spin_unlock(&lock, flags);
    }
    if (cpu->current == cpu->idle || --cpu->slice <= 0)
        __atomic_store_n(&cpu->need_switch, 1, __ATOMIC_RELAXED);
}

// On ne change pas de thread au milieu du traitement d'une interruption, mais
// juste après, une fois l'APIC prévenu. Le thread interrompu reprendra ici, et
// l'interruption se terminera normalement.
void sched_after_interrupt(void)
{
    if (!this_cpu()->current || !__atomic_load_n(&this_cpu()->need_switch, __ATOMIC_ACQUIRE))
        return;
    uint64_t flags = spin_lock(&lock);
    switch_thread();
    spin_unlock(&lock, flags);
}

// L'interruption VECTOR_WAKE ne fait rien par elle-même : elle sort le
// processeur de son sommeil, et sched_after_interrupt fait le reste
static void on_wake(struct interrupt_frame *f)
{
    (void)f;
}

static void idle(void *argument)
{
    (void)argument;
    for (;;)
        cpu_wait();
}

void sched_init(void)
{
    static struct thread main_thread = { .name = "main", .state = THREAD_RUNNING };
    struct cpu *cpu = this_cpu();
    main_thread.id = next_id++;
    interrupts_set_handler(VECTOR_WAKE, on_wake);
    cpu->idle = thread_prepare("idle", idle, 0);
    if (!cpu->idle)
        panic("out of memory for a thread");
    cpu->slice = SLICE_TICKS;
    cpu->current = &main_thread;
    thread_create("reaper", reaper, 0);
}

void sched_init_cpu(void)
{
    struct thread *t = kmalloc(sizeof(*t));
    if (!t)
        panic("out of memory for a thread");
    *t = (struct thread){ .name = "idle", .state = THREAD_RUNNING,
                          .id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED) };
    struct cpu *cpu = this_cpu();
    cpu->idle = t;
    cpu->current = t;
}
