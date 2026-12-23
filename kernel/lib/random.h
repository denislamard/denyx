// kernel/lib/random.h : des nombres que personne ne peut deviner
#ifndef RANDOM_H
#define RANDOM_H

#include <stddef.h>
#include <stdint.h>

void random_init(void);
void random_fill(void *buffer, size_t size);
// À chaque interruption : l'instant où elle arrive ajoute du hasard. `what` : ce qu'on
// sait d'elle (son numéro, ce qu'elle a interrompu). Peut être appelée de partout.
void random_event(uint64_t what);

#endif
