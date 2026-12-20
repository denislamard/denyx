// kernel/sync/mutex.h : un verrou qui endort
//
// Comme un spinlock, il ne laisse entrer qu'un thread à la fois. Mais ceux qui
// attendent dorment, et laissent le processeur aux autres. On peut donc le
// garder longtemps, et même dormir en le tenant. En échange, il est interdit
// dans une interruption, qui ne peut pas dormir.
#ifndef MUTEX_H
#define MUTEX_H

#include "sched/scheduler.h"

struct mutex {
    struct spinlock lock;           // protège les deux champs suivants
    int locked;
    struct thread_queue waiting;
};

void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);

#endif
