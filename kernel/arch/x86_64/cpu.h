// kernel/arch/x86_64/cpu.h : instructions du processeur que le C ne connaît pas
#ifndef CPU_H
#define CPU_H

#include <stdint.h>

// Les « ports » : un espace d'adresses à part, pour parler à certains
// périphériques (port série, clavier PS/2...)
static inline void outb(uint16_t port, uint8_t v)
{
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outw(uint16_t port, uint16_t v)
{
    __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t v;
    __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outl(uint16_t port, uint32_t v)
{
    __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}

static inline uint32_t inl(uint16_t port)
{
    uint32_t v;
    __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

// Les MSR : registres de réglage du processeur, désignés par un numéro
#define MSR_PAT 0x277           // les types de cache au choix d'une page (voir vmm.c)

static inline uint64_t rdmsr(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return (uint64_t)high << 32 | low;
}

static inline void wrmsr(uint32_t msr, uint64_t v)
{
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

// CR2 : l'adresse qui a provoqué la dernière faute de page
static inline uint64_t read_cr2(void)
{
    uint64_t v;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(v));
    return v;
}

// CR3 : l'adresse physique de la table de pages principale (PML4)
static inline uint64_t read_cr3(void)
{
    uint64_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

static inline void write_cr3(uint64_t v)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}

// CR0 et CR4 : des options du processeur, une par bit (voir user_mode.c)
static inline uint64_t read_cr0(void)
{
    uint64_t v;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(v));
    return v;
}

static inline void write_cr0(uint64_t v)
{
    __asm__ volatile ("mov %0, %%cr0" : : "r"(v) : "memory");
}

#define CR4_PGE (1ull << 7)             // pages globales

static inline uint64_t read_cr4(void)
{
    uint64_t v;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(v));
    return v;
}

static inline void write_cr4(uint64_t v)
{
    __asm__ volatile ("mov %0, %%cr4" : : "r"(v) : "memory");
}

// Change de pile et appelle `next`. On ne revient pas : l'ancienne pile est
// abandonnée. Le 0 empilé tient lieu d'adresse de retour.
__attribute__((noreturn)) static inline void switch_stack(uint64_t top, void (*next)(void))
{
    __asm__ volatile ("mov %0, %%rsp; xor %%ebp, %%ebp; push $0; jmp *%1"
                      : : "r"(top), "r"(next) : "memory");
    __builtin_unreachable();
}

#define MSR_EFER  0xC0000080
#define RFLAGS_IF (1ull << 9)           // les interruptions sont autorisées

// Coupe les interruptions et renvoie l'état d'avant (RFLAGS), pour pouvoir
// le remettre ensuite
static inline uint64_t interrupts_save(void)
{
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline int interrupts_enabled(void)
{
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0" : "=r"(flags));
    return (flags & RFLAGS_IF) != 0;
}

static inline void interrupts_restore(uint64_t flags)
{
    if (flags & RFLAGS_IF)
        __asm__ volatile ("sti" : : : "memory");
}

// À mettre dans une boucle d'attente : soulage le processeur
static inline void cpu_pause(void)
{
    __asm__ volatile ("pause");
}

static inline void interrupts_enable(void)
{
    __asm__ volatile ("sti");
}

static inline void interrupts_disable(void)
{
    __asm__ volatile ("cli");
}

// Dort jusqu'à la prochaine interruption
static inline void cpu_wait(void)
{
    __asm__ volatile ("hlt");
}

// Arrêt définitif : interruptions coupées, processeur endormi
__attribute__((noreturn)) static inline void cpu_halt(void)
{
    for (;;)
        __asm__ volatile ("cli; hlt");
}

#endif
