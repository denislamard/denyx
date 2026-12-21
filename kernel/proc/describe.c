// kernel/proc/describe.c : raconter un processus, pour /proc/<pid>
//
// Le processus continue pendant ce temps, et peut même se terminer. Tant qu'on tient
// process_lock, il reste dans la liste et sa mémoire reste là.
#include "proc/describe.h"
#include "arch/x86_64/timer.h"
#include "lib/kprintf.h"
#include "proc/process.h"
#include "sched/scheduler.h"

struct search {
    uint32_t pid;
    uint64_t index;
    struct process *found;
};

static void look(struct process *p, void *argument)
{
    struct search *s = argument;
    if (!s->found && (s->pid ? p->pid == s->pid : s->index-- == 0))
        s->found = p;
}

static struct process *find(uint32_t pid)       // avec le verrou
{
    struct search s = { .pid = pid };
    if (pid)
        process_each(look, &s);
    return s.found;
}

uint32_t process_number(uint64_t index)
{
    struct search s = { .index = index };
    uint64_t flags = spin_lock(&process_lock);
    process_each(look, &s);
    uint32_t pid = s.found ? s.found->pid : 0;
    spin_unlock(&process_lock, flags);
    return pid;
}

int process_owner(uint32_t pid, uint32_t *uid, uint32_t *gid)
{
    uint64_t flags = spin_lock(&process_lock);
    const struct process *p = find(pid);
    if (p) {
        *uid = p->identity.uid;
        *gid = p->identity.gid;
    }
    spin_unlock(&process_lock, flags);
    return p != 0;
}

static int status(struct process *p, char *text, int size)
{
    const struct identity *i = &p->identity;
    uint64_t ticks = __atomic_load_n(&p->thread->ticks, __ATOMIC_RELAXED);
    uint32_t ignored = 0, handled = 0;
    for (int s = 1; s < SIGNAL_COUNT; s++) {
        ignored |= (uint32_t)(p->handlers[s] == SIGNAL_IGNORE) << s;
        handled |= (uint32_t)(p->handlers[s] > SIGNAL_IGNORE) << s;
    }
    int n = format_text(text, size,
                        "Name:     %s\nState:    %s\nPid:      %u\nParent:   %u\nGroup:    %u\n"
                        "Console:  %d\nUid:      %u, started by %u\nGid:      %u, started by %u\n"
                        "Groups:  ", p->name, p->stopped ? "stopped"
                        : p->thread->state == THREAD_BLOCKED ? "waiting" : "running",
                        p->pid, p->parent->pid, p->group, p->console + 1,
                        i->uid, i->real_uid, i->gid, i->real_gid);
    for (int g = 0; g < i->group_count && n < size; g++)
        n += format_text(text + n, size - n, " %u", i->groups[g]);
    // Un chiffre hexadécimal pour quatre signaux : le bit n est le signal n
    n += format_text(text + n, size - n,
                     "\nUmask:    %u%u%u\nMemory:   %lu kB\nTime:     %lu.%02lu s\n"
                     "Signals:  waiting %08x, blocked %08x, ignored %08x, handled %08x\n",
                     i->umask >> 6 & 7, i->umask >> 3 & 7, i->umask & 7, p->memory.pages * 4,
                     ticks / TIMER_HZ, ticks % TIMER_HZ * 100 / TIMER_HZ, p->pending, p->blocked,
                     ignored, handled);
    return n;
}

static int command(struct process *p, char *text, int size)
{
    return format_text(text, size, "%s\n", p->command);
}

static int directory(struct process *p, char *text, int size)
{
    return format_text(text, size, "%s\n", p->directory);
}

static int areas(struct process *p, char *text, int size)
{
    return memory_list(&p->memory, text, size);
}

static int open_files(struct process *p, char *text, int size)
{
    return file_describe(&p->files, text, size);
}

static int describe(uint32_t pid, int (*how)(struct process *, char *, int), char *text, int size)
{
    uint64_t flags = spin_lock(&process_lock);
    struct process *p = find(pid);
    int n = p ? how(p, text, size) : 0;
    spin_unlock(&process_lock, flags);
    return n;
}

int describe_status(uint32_t pid, char *text, int size) { return describe(pid, status, text, size); }
int describe_command(uint32_t pid, char *text, int size) { return describe(pid, command, text, size); }
int describe_directory(uint32_t pid, char *text, int size) { return describe(pid, directory, text, size); }
int describe_memory(uint32_t pid, char *text, int size) { return describe(pid, areas, text, size); }
int describe_files(uint32_t pid, char *text, int size) { return describe(pid, open_files, text, size); }
