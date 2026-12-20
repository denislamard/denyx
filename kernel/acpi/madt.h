// kernel/acpi/madt.h : processeurs et contrôleurs d'interruptions
#ifndef MADT_H
#define MADT_H

#include <stdint.h>

#define MAX_CPUS      256
#define MAX_IOAPICS   8
#define MAX_OVERRIDES 16

struct madt_ioapic {
    uint64_t address;
    uint32_t gsi_base;              // numéro global de sa première entrée
};

// Une interruption ISA branchée ailleurs que sur l'entrée de même numéro
struct madt_override {
    uint8_t irq;
    uint32_t gsi;
    int active_low, level;
};

struct madt_info {
    int cpu_count;                  // processeurs présents, réveillés ou non
    int cpu_spare_count;            // emplacements vides : ajout possible à chaud
    uint32_t cpu_ids[MAX_CPUS];     // numéro d'APIC de chaque processeur présent
    int has_pic;                    // l'ancien PIC existe aussi
    int ioapic_count, override_count;
    struct madt_ioapic ioapics[MAX_IOAPICS];
    struct madt_override overrides[MAX_OVERRIDES];
};

extern struct madt_info madt;

// Renvoie 0 si la table est absente
int madt_init(void);

#endif
