// kernel/proc/pipe.c : les tubes, entre deux programmes
//
// Un tube est un petit tampon à deux bouts. Le lecteur attend quand il est vide, et
// l'écrivain quand il est plein. Quand tous les écrivains ont fermé leur bout, le
// lecteur reçoit 0 : la fin. C'est pourquoi chacun doit fermer ce qui ne lui sert
// pas.
#include "proc/pipe.h"
#include "fs/poll.h"
#include "lib/memory.h"
#include "mm/heap.h"

#define SIZE 4096
enum { READER, WRITER };

struct pipe {
    struct node ends[2];
    struct spinlock lock;           // protège tout ce qui suit
    int open[2];
    struct thread_queue can_read, can_write;
    uint32_t first, count;          // tampon circulaire
    uint8_t data[SIZE];
};

static int64_t read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    struct pipe *p = n->data;
    uint8_t *out = buffer;
    int error = 0;
    (void)offset;
    if (count == 0)
        return 0;
    uint64_t flags = spin_lock(&p->lock);
    while (p->count == 0 && p->open[WRITER] && !error)
        error = wait_or_interrupt(&p->can_read, &p->lock);
    uint64_t done = 0;
    for (; !error && done < count && p->count > 0; done++, p->count--) {
        out[done] = p->data[p->first];
        p->first = (p->first + 1) % SIZE;
    }
    wake_all(&p->can_write);
    spin_unlock(&p->lock, flags);
    poll_notify();
    return error ? error : (int64_t)done;
}

static int64_t write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    struct pipe *p = n->data;
    const uint8_t *in = buffer;
    uint64_t done = 0;
    int error = 0;
    (void)offset;
    uint64_t flags = spin_lock(&p->lock);
    while (done < count && !error) {
        if (!p->open[READER])
            error = ERROR_BROKEN_PIPE;
        else if (p->count == SIZE)
            error = wait_or_interrupt(&p->can_write, &p->lock);
        else {
            for (; done < count && p->count < SIZE; done++, p->count++)
                p->data[(p->first + p->count) % SIZE] = in[done];
            wake_all(&p->can_read);
            // Ici et pas à la fin : si le tube est plein, on va dormir au tour suivant,
            // et celui qui attend avec poll de quoi lire ne serait jamais prévenu
            poll_notify();
        }
    }
    spin_unlock(&p->lock, flags);
    return done ? (int64_t)done : error;
}

static void release(struct node *n)
{
    struct pipe *p = n->data;
    uint64_t flags = spin_lock(&p->lock);
    p->open[n == &p->ends[WRITER]] = 0;
    int last = !p->open[READER] && !p->open[WRITER];
    wake_all(&p->can_read);             // l'autre bout doit l'apprendre
    wake_all(&p->can_write);
    spin_unlock(&p->lock, flags);
    poll_notify();
    if (last)
        kfree(p);
}

// Pour SYS_POLL. Un tube dont l'autre bout est fermé ne fait plus attendre : lire
// donne la fin, écrire échoue.
static int poll(struct node *n)
{
    struct pipe *p = n->data;
    int writer = n == &p->ends[WRITER];
    uint64_t flags = spin_lock(&p->lock);
    int state = writer ? (p->open[READER] ? (p->count < SIZE ? POLL_WRITE : 0) : POLL_ERROR)
                       : (p->count ? POLL_READ : 0) | (p->open[WRITER] ? 0 : POLL_HANGUP);
    spin_unlock(&p->lock, flags);
    return state;
}

int pipe_open(struct file_table *t, int fds[2])
{
    static const struct node_operations
        read_operations = { .read = read, .release = release, .poll = poll },
        write_operations = { .write = write, .release = release, .poll = poll };
    struct pipe *p = kmalloc(sizeof(*p));
    if (!p)
        return ERROR_NO_MEMORY;
    memset(p, 0, sizeof(*p));
    for (int i = 0; i < 2; i++) {
        p->open[i] = 1;
        p->ends[i] = (struct node){
            .operations = i == READER ? &read_operations : &write_operations,
            .type = NODE_PIPE, .references = 1, .data = p,
        };
    }
    fds[0] = file_add(t, &p->ends[READER], OPEN_READ);
    if (fds[0] < 0) {
        node_put(&p->ends[WRITER]);
        return fds[0];
    }
    fds[1] = file_add(t, &p->ends[WRITER], OPEN_WRITE);
    if (fds[1] < 0) {
        file_close(t, fds[0]);
        return fds[1];
    }
    return 0;
}
