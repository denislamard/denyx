// kernel/proc/process.c : la vie des processus
#include "proc/process.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/smp.h"
#include "console/console.h"
#include "drivers/keyboard.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/vmm.h"

struct spinlock process_lock;
static struct process *all;
static int count;
static uint32_t next_pid = 1;
#define FOR_ROOT 16                     // places que les autres ne peuvent pas prendre
static uint32_t foreground[CONSOLE_COUNT];      // le groupe qui a le clavier

// Le noyau, vu comme le parent de ce qu'il lance et des orphelins
static struct process kernel_process = { .name = "kernel", .directory = "/",
                                        .identity.umask = 022 };

struct process *process_current(void)
{
    return thread_current()->process;
}

uint32_t process_parent(void)
{
    uint64_t flags = spin_lock(&process_lock);
    uint32_t pid = process_current()->parent->pid;
    spin_unlock(&process_lock, flags);
    return pid;
}

static struct process *current_or_kernel(void)
{
    struct process *p = process_current();
    return p ? p : &kernel_process;
}

struct identity *identity_current(void)
{
    // 0 tout au début, avant les threads
    struct thread *t = thread_current();
    return t && t->process ? &t->process->identity : &kernel_process.identity;
}

// ── Les arguments ──
int arguments_add(struct arguments *a, const char *text)
{
    size_t n = string_length(text) + 1;
    if (n > ARGUMENTS_SIZE - a->size)
        return ERROR_TOO_BIG;
    memcpy(a->text + a->size, text, n);
    a->size += n;
    return 0;
}

// ── Naissance ──
static void set_name(struct process *p, const char *path)
{
    const char *name = path;
    for (const char *c = path; *c; c++)
        if (*c == '/' && c[1])
            name = c + 1;
    format_text(p->name, sizeof(p->name), "%s", name);
}

static void set_command(struct process *p, const struct arguments *a)
{
    const char *word = a->text;
    int n = 0;
    p->command[0] = 0;
    for (int i = 0; i < a->count && n < (int)sizeof(p->command) - 1; i++) {
        n += format_text(p->command + n, (int)sizeof(p->command) - n, i ? " %s" : "%s", word);
        word += string_length(word) + 1;
    }
}

static void set_image(struct process *p, const struct image *image, struct interrupt_frame *f)
{
    p->memory = image->memory;
    *f = (struct interrupt_frame){
        .rip = image->entry, .rsp = image->stack, .rflags = USER_FLAGS,
        .cs = USER_CS, .ss = USER_DS,
    };
}

static void set_owner(struct process *p, const struct image *image)
{
    if (image->set_uid != KEEP_OWNER)
        p->identity.uid = image->set_uid;
    if (image->set_gid != KEEP_OWNER)
        p->identity.gid = image->set_gid;
}

// Le thread commence dans le noyau, puis passe en ring 3
static void enter(void *argument)
{
    struct process *p = argument;
    process_before_user(&p->start);
    user_enter(&p->start);
}

static void destroy(struct process *p)
{
    file_close_all(&p->files);
    memory_free(&p->memory);
    kfree(p);
}

// Lui donne un thread et un numéro, et le lance. Renvoie ce numéro. En cas
// d'échec, le processus est effacé.
static int launch(struct process *p)
{
    struct thread *t = thread_prepare(p->name, enter, p);
    if (!t) {
        destroy(p);
        return ERROR_NO_MEMORY;
    }
    t->process = p;
    t->space = p->memory.tables;
    t->fpu = p->fpu;
    p->thread = t;
    p->parent = current_or_kernel();

    // Un signal pour tout le groupe, arrivé pendant fork, vaut aussi pour l'enfant
    uint64_t flags = spin_lock(&process_lock);
    int error = count >= MAX_PROCESSES - (p->parent->identity.uid ? FOR_ROOT : 0) ? ERROR_TRY_AGAIN
              : p->parent->signal ? ERROR_INTERRUPTED : 0;
    if (!error) {
        count++;
        p->pid = next_pid++;
        p->stopped = p->parent->stopped;
        p->group = p->parent->group;
        p->console = p->parent->console;
        if (p->parent == &kernel_process)
            p->group = foreground[0] = p->pid;
        p->next = all;
        all = p;
    }
    int pid = (int)p->pid;              // dès son départ, p peut disparaître
    spin_unlock(&process_lock, flags);
    if (error) {
        thread_discard(t);
        destroy(p);
        return error;
    }
    thread_launch(t);
    return pid;
}

static struct process *new_process(void)
{
    struct process *p = kmalloc(sizeof(*p));
    if (p)
        memset(p, 0, sizeof(*p));
    return p;
}

int process_fork(const struct interrupt_frame *f)
{
    struct process *me = process_current(), *p = new_process();
    if (!p)
        return ERROR_NO_MEMORY;
    if (memory_copy(&me->memory, &p->memory)) {
        kfree(p);
        return ERROR_NO_MEMORY;
    }
    p->identity = me->identity;
    memcpy(p->name, me->name, sizeof(p->name));
    memcpy(p->command, me->command, sizeof(p->command));
    memcpy(p->directory, me->directory, sizeof(p->directory));
    memcpy(p->handlers, me->handlers, sizeof(p->handlers));
    p->signal_return = me->signal_return;
    p->blocked = me->blocked;
    file_share_all(&me->files, &p->files);
    fpu_save(p->fpu);                   // encore ceux du programme
    p->start = *f;
    p->start.rax = 0;                   // c'est à cela que l'enfant se reconnaît
    return launch(p);
}

int process_exec(struct interrupt_frame *f, const char *path, const struct arguments *a)
{
    struct process *p = process_current();
    struct thread *t = thread_current();
    struct image image;
    int error = image_load(path, a, &image);
    if (error)                          // l'ancien programme continue
        return error;

    struct address_space old = p->memory;
    set_image(p, &image, f);
    set_owner(p, &image);
    t->space = p->memory.tables;        // avant CR3 : on peut être interrompu ici
    vmm_switch(t->space);
    memory_free(&old);
    uint64_t flags = interrupts_save();
    fpu_reset(p->fpu);
    fpu_restore(p->fpu);
    interrupts_restore(flags);
    // Ses fonctions n'existent plus. Ce qu'il ignore et ce qu'il bloque ne change pas.
    flags = spin_lock(&process_lock);
    for (int i = 0; i < SIGNAL_COUNT; i++)
        if (p->handlers[i] > SIGNAL_IGNORE)
            p->handlers[i] = SIGNAL_DEFAULT;
    spin_unlock(&process_lock, flags);
    set_name(p, path);
    flags = spin_lock(&process_lock);
    set_command(p, a);
    spin_unlock(&process_lock, flags);
    return 0;
}

int process_run(const char *path, const char *const list[])
{
    struct process *p = new_process();
    struct arguments a = { .text = kmalloc(ARGUMENTS_SIZE) };
    struct image image;
    int error = p && a.text ? 0 : ERROR_NO_MEMORY;
    for (int i = 0; list[i] && !error; i++, a.count++)
        error = arguments_add(&a, list[i]);
    if (!error)
        error = image_load(path, &a, &image);
    if (!error)
        set_command(p, &a);
    kfree(a.text);
    if (error) {
        kfree(p);
        return error;
    }
    set_image(p, &image, &p->start);
    set_name(p, path);
    p->directory[0] = '/';
    p->identity = *identity_current();      // « kernel run » vient d'un utilisateur
    set_owner(p, &image);
    fpu_reset(p->fpu);
    for (int fd = 0; fd < 3; fd++)      // entrée, sortie, erreurs
        file_open(&p->files, "/dev/console", OPEN_READ_WRITE);
    int pid = launch(p), status = 0;
    if (pid < 0)
        return pid;
    process_wait(pid, &status, 0);
    return status;
}

// ── Fin ──
// Le programme que le noyau a lancé lui-même : init, le processus 1, d'habitude.
// Le noyau attend sa fin avant d'en lancer un autre, donc il y en a un au plus.
static struct process *first_program(void)      // avec le verrou
{
    for (struct process *p = all; p; p = p->next)
        if (p->parent == &kernel_process && !p->orphan && !p->finished)
            return p;
    return 0;
}

static void tell_parent(const struct process *p);

static int stops(int signal)
{
    return signal == SIGNAL_STOP || signal == SIGNAL_STOP_KEY || signal == SIGNAL_STOP_READ;
}

// Renvoie 0 si le signal n'a pas d'effet
int process_send_signal(struct process *p, int signal)
{
    if (p->finished)
        return 0;
    uint64_t handler = p->handlers[signal];
    int blocked = p->blocked >> signal & 1;
    if (signal == SIGNAL_CONTINUE) {
        if (p->stopped)
            __atomic_store_n(&p->resumed_since, 1, __ATOMIC_RELEASE);
        p->stopped = p->stop_reported = 0;
        wake_all(&p->resumed);
        if (handler > SIGNAL_IGNORE)
            p->pending |= 1u << signal;
        if (p->pending & ~p->blocked)   // reçus pendant qu'il était suspendu
            thread_interrupt(p->thread);
        return 1;
    }
    if (signal != SIGNAL_KILL && signal != SIGNAL_STOP
        && (handler == SIGNAL_IGNORE || (signal == SIGNAL_CHILD && !handler)))
        return 0;
    // Une fonction à lui, ou à garder pour plus tard : voir signal.c
    if (handler > SIGNAL_IGNORE || blocked) {
        p->pending |= 1u << signal;
        if (!blocked && !p->stopped)
            thread_interrupt(p->thread);
        return 1;
    }
    if (stops(signal)) {
        // S'il attend dans le noyau, il peut y rester : il ne reviendra pas en ring 3.
        // Il doit seulement laisser le clavier.
        if (p == first_program())       // le noyau attendrait sa fin pour toujours
            return 0;
        if (!p->stopped) {
            __atomic_store_n(&p->stopped, signal, __ATOMIC_RELEASE);
            wake_all(&p->parent->waiting);
            tell_parent(p);
            keyboard_wake_readers();
        }
        return 1;
    }
    if (!p->signal)
        p->signal = signal;
    thread_interrupt(p->thread);
    return 1;
}

// Un enfant est fini ou suspendu
static void tell_parent(const struct process *p)
{
    if (p->parent != &kernel_process)
        process_send_signal(p->parent, SIGNAL_CHILD);
}

static int signal_group(uint32_t group, int signal)     // avec le verrou
{
    int n = 0;
    for (struct process *p = all; p; p = p->next)
        if (p->group == group)
            n += process_send_signal(p, signal);
    return n;
}

static void unlink(struct process *p)           // avec le verrou
{
    struct process **place = &all;
    while (*place != p)
        place = &(*place)->next;
    *place = p->next;
    count--;
}

void process_exit(int status)
{
    struct thread *t = thread_current();
    struct process *p = t->process, *next, *garbage = 0, *heir;
    file_close_all(&p->files);

    // Quitter son espace d'adressage avant de l'effacer. Le nom et les registres
    // aussi sont dans p, qui n'existera bientôt plus.
    t->name = "finished";
    t->fpu = 0;
    t->space = 0;
    vmm_switch(vmm_kernel_space());
    memory_free(&p->memory);

    // Ses enfants passent au premier programme, ou au noyau si c'est lui qui finit
    uint64_t flags = spin_lock(&process_lock);
    heir = first_program();
    for (struct process *child = all; child; child = next) {
        next = child->next;
        if (child->parent != p)
            continue;
        // Suspendu, il n'a plus personne pour le faire reprendre
        if (child->stopped)
            process_send_signal(child, SIGNAL_HANGUP);
        if (heir && heir != p) {
            child->parent = heir;
            if (child->finished)
                wake_all(&heir->waiting);
            continue;
        }
        child->parent = &kernel_process;
        child->orphan = 1;
        if (child->finished) {          // personne ne lira plus son résultat
            unlink(child);
            child->next = garbage;
            garbage = child;
        }
    }
    t->process = 0;
    p->finished = 1;
    p->status = status;
    p->thread = 0;
    if (p->orphan) {
        unlink(p);
        p->next = garbage;
        garbage = p;
    } else {
        wake_all(&p->parent->waiting);
        tell_parent(p);
    }
    spin_unlock(&process_lock, flags);  // p appartient maintenant à son parent

    while (garbage) {
        next = garbage->next;
        kfree(garbage);
        garbage = next;
    }
    thread_exit();
}

int process_wait(int pid, int *status, int options)
{
    struct process *me = current_or_kernel();
    int result = 0, interrupted = 0;
    uint64_t flags = spin_lock(&process_lock);
    while (!result) {
        struct process *p = all, *child = 0;
        for (; p; p = p->next)
            if (p->parent == me && !p->orphan && (pid < 0 || p->pid == (uint32_t)pid)) {
                child = p;
                if (p->finished || (options & WAIT_STOPPED && p->stopped && !p->stop_reported))
                    break;
            }
        if (p && !p->finished) {
            p->stop_reported = 1;
            *status = p->stopped << 8 | 0x7F;
            result = (int)p->pid;
        } else if (p) {
            unlink(p);
            *status = p->status;
            result = (int)p->pid;
            kfree(p);
        } else if (!child)
            result = ERROR_NO_CHILD;
        else if (options & WAIT_NO_HANG)
            break;
        else if (interrupted)           // regarder une dernière fois : l'enfant qui finit
            result = interrupted;       // envoie aussi un signal
        else
            interrupted = wait_or_interrupt(&me->waiting, &process_lock);
    }
    spin_unlock(&process_lock, flags);
    return result;
}

// ── Les signaux ──
static struct process *find_pid(int pid)                // avec le verrou
{
    struct process *p = all;
    while (p && p->pid != (uint32_t)pid)
        p = p->next;
    return p;
}

static int group_exists(uint32_t group)                 // avec le verrou
{
    for (struct process *p = all; p; p = p->next)
        if (p->group == group)
            return 1;
    return 0;
}

// Chacun commande ses propres programmes. Reprendre est toujours permis sur sa console :
// le shell doit pouvoir réveiller « su », qui n'est plus à lui.
static int may_signal(const struct process *p, int signal)
{
    const struct process *me = current_or_kernel();
    const struct identity *i = &me->identity, *other = &p->identity;
    return !i->uid || i->uid == other->real_uid || i->real_uid == other->real_uid
        || (signal == SIGNAL_CONTINUE && me->console == p->console);
}

int process_kill(int pid, int signal)
{
    if (signal < 0 || signal >= SIGNAL_COUNT)
        return ERROR_INVALID;
    uint64_t flags = spin_lock(&process_lock);
    const struct process *first = first_program();
    struct process *p = find_pid(pid);
    uint32_t group = pid < 0 ? -(uint32_t)pid : 0;
    int error = !p && !(group && group_exists(group)) ? ERROR_NO_PROCESS
              : signal && first && (p == first || group == first->group) ? ERROR_INVALID : 0;
    if (error || !signal)               // 0 : demander seulement s'il existe
        ;
    else if (p) {
        if (may_signal(p, signal))
            process_send_signal(p, signal);
        else
            error = ERROR_NOT_PERMITTED;
    } else {
        error = ERROR_NOT_PERMITTED;    // sauf si l'un d'eux est à nous
        for (p = all; p; p = p->next)
            if (p->group == group && may_signal(p, signal)) {
                process_send_signal(p, signal);
                error = 0;
            }
    }
    spin_unlock(&process_lock, flags);
    return error;
}

// Ctrl+C ou Ctrl+Z : pour le groupe au premier plan
static int on_signal_key(int console, int signal)
{
    uint64_t flags = spin_lock(&process_lock);
    int n = signal_group(foreground[console], signal);
    spin_unlock(&process_lock, flags);
    return n;
}

int process_set_group(int pid, int group)
{
    struct process *me = process_current();
    uint64_t flags = spin_lock(&process_lock);
    struct process *p = pid ? find_pid(pid) : me;
    int error = !p || (p != me && p->parent != me) ? ERROR_NO_PROCESS
              : group && (uint32_t)group != p->pid && !group_exists((uint32_t)group)
              ? ERROR_INVALID : 0;
    if (!error)
        p->group = group ? (uint32_t)group : p->pid;
    spin_unlock(&process_lock, flags);
    return error;
}

int process_get_group(int pid)
{
    uint64_t flags = spin_lock(&process_lock);
    const struct process *p = pid ? find_pid(pid) : process_current();
    int group = p ? (int)p->group : ERROR_NO_PROCESS;
    spin_unlock(&process_lock, flags);
    return group;
}

static void hang_up(struct process *p, void *argument)
{
    const struct process *me = argument;
    if (p->console == me->console && (p->identity.uid || p->identity.real_uid))
        process_send_signal(p, SIGNAL_KILL);
}

int process_hang_up(void)
{
    uint64_t flags = spin_lock(&process_lock);
    process_each(hang_up, process_current());
    spin_unlock(&process_lock, flags);
    return 0;
}

int process_set_foreground(int group)
{
    uint32_t *mine = &foreground[process_current()->console];
    uint64_t flags = spin_lock(&process_lock);
    int result = group && !group_exists((uint32_t)group) ? ERROR_NO_PROCESS
               : process_current()->signal ? ERROR_INTERRUPTED : 0;     // il se termine
    if (group && !result)
        __atomic_store_n(mine, (uint32_t)group, __ATOMIC_RELEASE);
    if (!result)
        result = (int)*mine;
    spin_unlock(&process_lock, flags);
    keyboard_wake_readers();
    return result;
}

int process_use_console(int number)
{
    struct process *p = process_current();
    if (number < 0 || number > CONSOLE_COUNT)
        return ERROR_INVALID;
    if (number) {
        p->console = number - 1;
        keyboard_use_console(p->console);
    }
    return p->console + 1;
}

static int caller_console(void)
{
    const struct thread *t = thread_current();  // 0 au réveil d'un processeur
    return t && t->process ? t->process->console : 0;
}

// Sans le verrou : keyboard.c l'appelle avec le sien, et send_signal fait l'inverse
int process_in_foreground(void)
{
    const struct process *p = process_current();
    return !p || (__atomic_load_n(&p->group, __ATOMIC_ACQUIRE)
                  == __atomic_load_n(&foreground[p->console], __ATOMIC_ACQUIRE)
                  && !__atomic_load_n(&p->stopped, __ATOMIC_ACQUIRE));
}

// Reste là tant que le programme est suspendu. Renvoie une erreur s'il doit finir.
static int wait_resumed(struct process *p)              // avec le verrou
{
    int error = 0;
    while (p->stopped && !error)
        error = wait_or_interrupt(&p->resumed, &process_lock);
    return error;
}

int process_wait_foreground(void)
{
    struct process *p = process_current();
    int error = 0;
    uint64_t flags = spin_lock(&process_lock);
    while (!error && !process_in_foreground())
        if (!p->stopped && !signal_group(p->group, SIGNAL_STOP_READ))
            error = ERROR_IO;           // il refuse d'être suspendu
        else
            error = wait_resumed(p);
    spin_unlock(&process_lock, flags);
    return error;
}

int process_was_resumed(void)
{
    return __atomic_exchange_n(&process_current()->resumed_since, 0, __ATOMIC_ACQ_REL);
}

void process_each(void (*work)(struct process *p, void *argument), void *argument)
{
    for (struct process *p = all; p; p = p->next)
        if (!p->finished)
            work(p, argument);
}

void process_init(void)
{
    keyboard_on_signal = on_signal_key;
    console_of_caller = caller_console;
}

// ── Les fautes ──
static int signal_of(uint64_t vector)
{
    switch (vector) {
    case 0: case 16: case 19: return SIGNAL_MATH;
    case 1: case 3:           return SIGNAL_TRAP;
    case 6:                   return SIGNAL_ILLEGAL;
    case 17:                  return SIGNAL_BUS;
    default:                  return SIGNAL_MEMORY;
    }
}

void process_fault(struct interrupt_frame *f)
{
    struct process *p = process_current();
    uint64_t address = read_cr2();      // avant toute autre faute
    int page_fault = f->vector == 14, error = 0;
    interrupts_enable();                // la page est peut-être à lire sur le disque
    // Bit 1 : il écrivait ; bit 4 : il exécutait
    int access = f->error & 16 ? MEMORY_EXECUTE : f->error & 2 ? MEMORY_WRITE : MEMORY_READ;
    // Recommencer ne sert à rien si la page était déjà bonne : il ferait la même faute
    // pour toujours
    if (page_fault && memory_is_ready(&p->memory, address, access))
        error = ERROR_BAD_ADDRESS;
    if (page_fault && !error && !(error = memory_touch(&p->memory, address, access))) {
        interrupts_disable();
        return;
    }

    int signal = error == ERROR_NO_MEMORY ? SIGNAL_KILL
               : page_fault && error != ERROR_BAD_ADDRESS ? SIGNAL_BUS : signal_of(f->vector);
    if (signal != SIGNAL_KILL && signal_handle_fault(f, signal)) {
        interrupts_disable();
        return;
    }
    kprintf("%s (process %u): %s at %p\n", p->name, p->pid,
            error == ERROR_NO_MEMORY ? "out of memory" : exception_name(f->vector),
            (void *)f->rip);
    if (page_fault && error == ERROR_BAD_ADDRESS)
        exception_explain_page_fault(f->error, address);
    process_exit(signal);
}

int process_list(char *text, int size)
{
    int n = format_text(text, size, "  PID  PARENT   USER  CONSOLE  STATE         TIME   MEMORY  NAME\n");
    uint64_t flags = spin_lock(&process_lock);
    for (const struct process *p = all; p && n < size - 1; p = p->next) {
        const char *state = p->finished ? "finished"
                          : p->stopped ? "stopped"
                          : p->thread->state == THREAD_BLOCKED ? "waiting" : "running";
        // Le temps passé sur les processeurs, en secondes, et la mémoire en Ko
        uint64_t ticks = p->thread ? __atomic_load_n(&p->thread->ticks, __ATOMIC_RELAXED) : 0;
        n += format_text(text + n, size - n, "%5u  %6u  %5u  %7d  %-8s  %5lu.%02lu  %7lu  %s\n", p->pid,
                         p->parent->pid, p->identity.uid, p->console + 1, state, ticks / TIMER_HZ,
                         ticks % TIMER_HZ * 100 / TIMER_HZ,
                         p->finished ? 0 : p->memory.pages * 4, p->name);
    }
    spin_unlock(&process_lock, flags);
    return n;
}
