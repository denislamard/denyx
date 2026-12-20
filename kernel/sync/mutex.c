// kernel/sync/mutex.c : un verrou qui endort
#include "sync/mutex.h"
#include "lib/kprintf.h"

void mutex_lock(struct mutex *m)
{
    uint64_t flags = spin_lock(&m->lock);
    while (m->locked)
        wait_on(&m->waiting, &m->lock);
    m->locked = 1;
    spin_unlock(&m->lock, flags);
}

void mutex_unlock(struct mutex *m)
{
    uint64_t flags = spin_lock(&m->lock);
    if (!m->locked)
        panic("mutex_unlock: this mutex is not locked");
    m->locked = 0;
    wake_one(&m->waiting);
    spin_unlock(&m->lock, flags);
}
