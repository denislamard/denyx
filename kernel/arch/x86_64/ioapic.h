// kernel/arch/x86_64/ioapic.h : l'I/O APIC, qui relie les périphériques
#ifndef IOAPIC_H
#define IOAPIC_H

#include <stdint.h>

// Coupe toutes les entrées, et l'ancien PIC s'il existe
void ioapic_init(void);

// Envoie une interruption ISA (clavier = 1...) vers un numéro de l'IDT, sur ce
// processeur. Renvoie 0 si aucun I/O APIC ne gère cette entrée.
int ioapic_route_isa(uint8_t irq, uint8_t vector);

#endif
