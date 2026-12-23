// kernel/fs/poll.c : attendre plusieurs fichiers ouverts à la fois
//
// Chaque sorte de fichier sait dire, sans attendre, ce qu'on peut en faire tout de
// suite : la fonction `poll` de son nœud (vfs.h). Il reste à dormir quand aucun n'est
// prêt, sans manquer le réveil.
//
// Un thread ne peut dormir que dans une file. Plutôt que d'en avoir une par fichier
// surveillé, il y en a une seule pour tout le monde : chaque événement réveille tous
// ceux qui attendent ici, et chacun regarde de nouveau sa liste. C'est un peu de
// travail pour rien quand l'événement n'était pas pour lui, mais ils sont très peu
// nombreux.
//
// Le piège : l'événement qui arrive juste après qu'on a regardé la liste, et juste
// avant qu'on s'endorme. `generation` compte les événements. On note sa valeur avant de
// regarder : si elle a changé au moment de dormir, on recommence au lieu de dormir.
#include "fs/poll.h"
#include "sched/scheduler.h"

static struct spinlock lock;            // protège ce qui suit
static struct thread_queue waiting;
static uint64_t generation;

void poll_notify(void)
{
    uint64_t flags = spin_lock(&lock);
    generation++;
    wake_all(&waiting);
    spin_unlock(&lock, flags);
}

// Ce qu'on peut faire de ce fichier tout de suite
static int state_of(struct file_table *t, int fd)
{
    struct node *n;
    int flags;
    if (file_node(t, fd, &n, &flags))
        return POLL_INVALID;
    // Sans fonction poll, c'est un fichier ordinaire : il ne fait jamais attendre
    int state = n->operations->poll ? n->operations->poll(n) : POLL_READ | POLL_WRITE;
    node_put(n);
    return state;
}

int poll_files(struct file_table *t, struct poll_entry *entries, int count, int64_t ms)
{
    uint64_t end = ms > 0 ? timer_ticks() + ((uint64_t)ms * TIMER_HZ + 999) / 1000 : 0;
    for (;;) {
        uint64_t flags = spin_lock(&lock);
        uint64_t seen = generation;
        spin_unlock(&lock, flags);

        // Sans notre verrou : regarder une socket peut faire attendre net_lock
        int ready = 0;
        for (int i = 0; i < count; i++) {
            struct poll_entry *e = &entries[i];
            e->result = 0;
            if (e->fd < 0)                      // une place laissée vide, comme sous Linux
                continue;
            // Les ennuis sont toujours signalés, même si on ne les a pas demandés
            e->result = (int16_t)(state_of(t, e->fd)
                                  & (e->events | POLL_ERROR | POLL_HANGUP | POLL_INVALID));
            ready += e->result != 0;
        }
        if (ready || !ms)
            return ready;
        uint64_t now = timer_ticks();
        if (end && now >= end)
            return 0;

        int error = 0;
        flags = spin_lock(&lock);
        if (generation == seen)
            error = end ? wait_or_interrupt_ms(&waiting, &lock,
                                               (uint32_t)((end - now) * 1000 / TIMER_HZ + 1))
                        : wait_or_interrupt(&waiting, &lock);
        spin_unlock(&lock, flags);
        if (error)
            return error;
    }
}
