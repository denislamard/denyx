// kernel/arch/x86_64/lapic.h : l'APIC local
#ifndef LAPIC_H
#define LAPIC_H

#include <stdint.h>

void lapic_init(void);              // sur le processeur de démarrage
void lapic_enable(void);            // sur chaque autre processeur
uint32_t lapic_id(void);
int lapic_is_x2apic(void);
void lapic_end_of_interrupt(void);

// Les messages entre processeurs (IPI, Inter-Processor Interrupt)
void lapic_send_init(uint32_t apic_id);
void lapic_send_startup(uint32_t apic_id, uint64_t page);   // page sous 1 Mo
void lapic_send_nmi_to_others(void);
void lapic_send_interrupt(uint32_t apic_id, int vector);
void lapic_send_interrupt_to_others(int vector);

// Le timer de l'APIC : un compteur qui descend, puis déclenche VECTOR_TIMER
void lapic_timer_start_count(void);             // décompte sans interruption
uint32_t lapic_timer_elapsed(void);             // unités écoulées depuis
void lapic_timer_start_periodic(uint32_t count);

#endif
