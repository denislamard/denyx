// kernel/drivers/clock.h : une horloge de vitesse connue, pour mesurer
#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

// Choisit l'horloge : HPET, sinon timer ACPI. Renvoie 0 si aucune ne marche.
int clock_init(void);
void clock_wait_ms(uint32_t ms);
// Microsecondes depuis clock_init, très précises (le compteur du processeur)
uint64_t clock_us(void);

#endif
