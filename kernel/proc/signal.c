// kernel/proc/signal.c : appeler la fonction qu'un programme a choisie pour un signal
//
// Le programme est interrompu n'importe où, même au milieu d'un calcul. Juste avant de
// le laisser reprendre, on pose sur sa pile tout son état, puis on change deux
// registres : il « reprend » au début de sa fonction. Quand elle se termine, elle
// revient dans un petit morceau de la libc, qui appelle SYS_SIGNAL_RETURN : on relit
// l'état gardé sur la pile, et il continue comme si rien ne s'était passé.
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/gdt.h"
#include "lib/memory.h"
#include "proc/process.h"

// Ce qui est posé sur la pile du programme
struct signal_frame {
    uint64_t back;                      // où sa fonction reviendra
    uint64_t blocked;                   // les signaux qu'il bloquait
    struct interrupt_frame state;
    uint8_t fpu[FPU_SIZE];
};

#define RED_ZONE  128                   // sous la pile, gcc s'en sert sans le dire
// Les bits de RFLAGS qu'un programme a le droit de choisir : résultats des calculs, pas
// à pas (8), sens des copies (10), AC (18) et ID (21)
#define USER_BITS (0xCD5ull | 1ull << 8 | 1ull << 18 | 1ull << 21)

static uint32_t bit(int signal)
{
    return 1u << signal;
}

static int give_to_handler(struct process *p, struct interrupt_frame *f, int signal)
{
    struct signal_frame s = { .back = p->signal_return, .state = *f };
    uint8_t fpu[FPU_SIZE] __attribute__((aligned(16)));
    fpu_save(fpu);                      // encore ceux du programme
    memcpy(s.fpu, fpu, sizeof(fpu));

    uint64_t flags = spin_lock(&process_lock);
    uint64_t handler = p->handlers[signal];
    s.blocked = p->blocked;
    if (p->waiting_signal) {            // SYS_SIGNAL_WAIT avait changé ce qu'il bloque
        s.blocked = p->blocked_before;
        p->waiting_signal = 0;
    }
    p->blocked = (uint32_t)s.blocked | bit(signal);
    p->pending &= ~bit(signal);
    spin_unlock(&process_lock, flags);

    // Une fonction C suppose que la pile est un multiple de 16, adresse de retour en plus
    uint64_t rsp = ((f->rsp - RED_ZONE - sizeof(s)) & ~15ull) - 8;
    if (rsp >= USER_END || user_write(rsp, &s, sizeof(s)))
        return 0;                       // plus de pile
    *f = (struct interrupt_frame){
        .rip = handler, .rsp = rsp, .rdi = (uint64_t)signal, .rflags = USER_FLAGS,
        .cs = USER_CS, .ss = USER_DS,
    };
    return 1;
}

int signal_handle_fault(struct interrupt_frame *f, int signal)
{
    struct process *p = process_current();
    return p->handlers[signal] > SIGNAL_IGNORE && !(p->blocked & bit(signal))
        && give_to_handler(p, f, signal);
}

void process_before_user(struct interrupt_frame *f)
{
    struct thread *t = thread_current();
    struct process *p = t->process;
    if (!__atomic_load_n(&p->stopped, __ATOMIC_ACQUIRE)
        && !__atomic_load_n(&t->interrupted, __ATOMIC_ACQUIRE))
        return;
    interrupts_enable();                // écrire sur sa pile peut demander une page
    uint64_t flags = spin_lock(&process_lock);
    for (;;) {
        int signal = p->signal;
        if (!signal && p->stopped) {    // seule la fin peut l'en sortir, ou CONTINUE
            t->interrupted = 0;
            wait_or_interrupt(&p->resumed, &process_lock);
            continue;
        }
        uint32_t ready = p->pending & ~p->blocked;
        if (!signal && !ready)
            break;
        int next = ready ? __builtin_ctz(ready) : 0;
        if (!signal && p->handlers[next] <= SIGNAL_IGNORE) {
            p->pending &= ~bit(next);   // il n'est plus bloqué : l'effet habituel
            process_send_signal(p, next);
            continue;
        }
        spin_unlock(&process_lock, flags);
        if (signal)
            process_exit(signal);
        if (!give_to_handler(p, f, next))
            process_exit(SIGNAL_MEMORY);
        flags = spin_lock(&process_lock);
    }
    t->interrupted = 0;
    if (p->waiting_signal) {
        p->blocked = p->blocked_before;
        p->waiting_signal = 0;
        t->interrupted = (p->pending & ~p->blocked) != 0;
    }
    spin_unlock(&process_lock, flags);
    interrupts_disable();
}

// ── Les appels système ──
int signal_set(int signal, uint64_t handler, uint64_t back)
{
    struct process *p = process_current();
    if (signal <= 0 || signal >= SIGNAL_COUNT || signal == SIGNAL_KILL || signal == SIGNAL_STOP)
        return ERROR_INVALID;
    if (handler > SIGNAL_IGNORE && (handler < USER_START || handler >= USER_END
                                    || back < USER_START || back >= USER_END))
        return ERROR_BAD_ADDRESS;
    uint64_t flags = spin_lock(&process_lock);
    p->handlers[signal] = handler;
    if (handler > SIGNAL_IGNORE)
        p->signal_return = back;
    if (handler == SIGNAL_IGNORE)
        p->pending &= ~bit(signal);
    spin_unlock(&process_lock, flags);
    return 0;
}

static void set_blocked(struct process *p, uint32_t blocked)     // avec le verrou
{
    p->blocked = blocked & ~(bit(SIGNAL_KILL) | bit(SIGNAL_STOP));
    if (p->pending & ~p->blocked)       // ils attendaient cela
        thread_interrupt(p->thread);
}

int64_t signal_block(uint32_t blocked, int change)
{
    struct process *p = process_current();
    uint64_t flags = spin_lock(&process_lock);
    int64_t old = p->blocked;
    if (change)
        set_blocked(p, blocked);
    spin_unlock(&process_lock, flags);
    return old;
}

int signal_wait(uint32_t blocked)
{
    struct process *p = process_current();
    struct thread_queue nobody = { 0 };
    int error = 0;
    uint64_t flags = spin_lock(&process_lock);
    p->blocked_before = p->blocked;
    p->waiting_signal = 1;
    set_blocked(p, blocked);
    while (!error)
        error = wait_or_interrupt(&nobody, &process_lock);
    spin_unlock(&process_lock, flags);
    return error;
}

void signal_return(struct interrupt_frame *f)
{
    struct process *p = process_current();
    struct signal_frame s;
    uint8_t fpu[FPU_SIZE] __attribute__((aligned(16)));
    // Le programme a pu écrire n'importe quoi à cet endroit : ne reprendre que ce qui ne
    // lui donne aucun droit de plus
    if (user_read(&s, f->rsp - 8, sizeof(s)) || s.state.rip >= USER_END
        || s.state.rsp > USER_END)
        process_exit(SIGNAL_MEMORY);
    fpu_save(fpu);
    uint32_t known = *(uint32_t *)(fpu + 28), *mxcsr = (uint32_t *)(s.fpu + 24);
    *mxcsr &= known ? known : 0xFFBF;   // un bit inconnu ferait une faute, ici
    memcpy(fpu, s.fpu, sizeof(fpu));
    *f = s.state;
    f->cs = USER_CS;
    f->ss = USER_DS;
    f->rflags = (s.state.rflags & USER_BITS) | USER_FLAGS;
    uint64_t flags = spin_lock(&process_lock);
    set_blocked(p, (uint32_t)s.blocked);
    spin_unlock(&process_lock, flags);
    fpu_restore(fpu);
    process_before_user(f);             // d'autres attendent peut-être
    user_enter(f);                      // sysret perdrait RCX et R11
}

// ── L'alarme ──
static uint64_t next_alarm;             // 0 = aucune ; le plus proche battement utile

int64_t signal_alarm(uint64_t ms)
{
    struct process *p = process_current();
    uint64_t now = timer_ticks(), flags = spin_lock(&process_lock);
    int64_t left = p->alarm > now ? (int64_t)((p->alarm - now) * 1000 / TIMER_HZ) : 0;
    p->alarm = ms ? now + (ms * TIMER_HZ + 999) / 1000 + 1 : 0;
    if (p->alarm && (!next_alarm || p->alarm < next_alarm))
        __atomic_store_n(&next_alarm, p->alarm, __ATOMIC_RELEASE);
    spin_unlock(&process_lock, flags);
    return left;
}

static void check_alarm(struct process *p, void *argument)
{
    uint64_t now = *(uint64_t *)argument;
    if (p->alarm && p->alarm <= now) {
        p->alarm = 0;
        process_send_signal(p, SIGNAL_ALARM);
    }
    if (p->alarm && (!next_alarm || p->alarm < next_alarm))
        next_alarm = p->alarm;
}

void signal_tick(void)
{
    uint64_t now = timer_ticks(), next = __atomic_load_n(&next_alarm, __ATOMIC_ACQUIRE);
    if (!next || now < next)
        return;
    uint64_t flags = spin_lock(&process_lock);
    next_alarm = 0;
    process_each(check_alarm, &now);
    spin_unlock(&process_lock, flags);
}
