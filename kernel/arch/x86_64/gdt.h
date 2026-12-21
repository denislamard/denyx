// kernel/arch/x86_64/gdt.h : segments et piles de secours
#ifndef GDT_H
#define GDT_H

#include <stdint.h>

#define KERNEL_CS 0x08
#define KERNEL_DS 0x10
// Pour le ring 3 : les 2 bits du bas donnent le niveau. L'ordre, données puis
// code, est imposé par l'instruction sysret.
#define USER_DS   (0x18 | 3)
#define USER_CS   (0x20 | 3)

// Numéros des piles de secours dans la TSS (IST, Interrupt Stack Table)
enum { IST_DOUBLE_FAULT = 1, IST_NMI = 2, IST_MACHINE_CHECK = 3 };
#define EMERGENCY_STACKS     3
#define EMERGENCY_STACK_SIZE 16384

struct tss {
    uint32_t reserved0;
    uint64_t rsp[3];                // piles des niveaux 0 à 2
    uint64_t reserved1;
    uint64_t ist[7];                // piles de secours IST 1 à 7
    uint64_t reserved2;
    uint16_t reserved3, io_map;
} __attribute__((packed));

struct cpu;

// Remplit la GDT et la TSS de ce processeur, et les met en service. `stacks` :
// la place pour ses EMERGENCY_STACKS piles de secours.
void gdt_init(struct cpu *cpu, uint8_t *stacks);

#endif
