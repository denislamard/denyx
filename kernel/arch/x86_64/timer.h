// kernel/arch/x86_64/timer.h : le battement régulier du noyau
#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

#define TIMER_HZ 250                // battements par seconde

// Règle le timer d'après l'horloge de référence (drivers/clock.h), qui doit
// être prête. Les battements commencent quand on autorise les interruptions.
void timer_init(void);
void timer_start(void);             // sur chaque autre processeur, au même rythme
uint64_t timer_ticks(void);         // battements du processeur de démarrage

#endif
