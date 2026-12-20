// kernel/sync/spinlock.h : un verrou entre processeurs
//
// Deux processeurs qui modifient la même donnée au même moment l'abîment. Un
// verrou n'en laisse entrer qu'un à la fois ; les autres tournent en rond en
// attendant (« spin »), donc il faut le garder très peu de temps.
//
// Il marche comme les tickets d'un guichet : chacun prend un numéro, puis
// attend qu'on l'appelle. Le premier arrivé est le premier servi.
//
//   static struct spinlock lock;
//   uint64_t flags = spin_lock(&lock);
//   ...
//   spin_unlock(&lock, flags);
#ifndef SPINLOCK_H
#define SPINLOCK_H

#include <stdint.h>

#include "arch/x86_64/cpu.h"

struct spinlock {
    uint32_t next;                  // prochain ticket à distribuer
    uint32_t serving;               // ticket autorisé à entrer
};

// Les interruptions sont coupées tant qu'on tient le verrou. Sinon, une
// interruption qui voudrait le même verrou attendrait pour toujours : le code
// qui doit le rendre est justement celui qu'elle a interrompu.
static inline uint64_t spin_lock(struct spinlock *l)
{
    uint64_t flags = interrupts_save();
    // « atomic » : lire et augmenter en une seule opération, que deux
    // processeurs ne peuvent pas faire en même temps
    uint32_t ticket = __atomic_fetch_add(&l->next, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&l->serving, __ATOMIC_ACQUIRE) != ticket)
        cpu_pause();
    return flags;
}

static inline void spin_unlock(struct spinlock *l, uint64_t flags)
{
    __atomic_store_n(&l->serving, l->serving + 1, __ATOMIC_RELEASE);
    interrupts_restore(flags);      // dans l'état où elles étaient
}

#endif
