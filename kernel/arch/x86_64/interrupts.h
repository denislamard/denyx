// kernel/arch/x86_64/interrupts.h : IDT, exceptions et interruptions
#ifndef INTERRUPTS_H
#define INTERRUPTS_H

#include <stdint.h>

// Les 256 numéros possibles
enum {
    // 0 à 31 : exceptions, choisies par Intel (faute de page = 14...)
    VECTOR_PIC      = 0x20,     // 0x20 à 0x2F : ancien PIC, éteint
    VECTOR_TIMER    = 0x30,
    VECTOR_WAKE     = 0x31,     // entre processeurs : il y a du travail
    VECTOR_CALL     = 0x32,     // entre processeurs : exécute cette fonction
    VECTOR_IRQ      = 0x40,     // à partir d'ici : les périphériques
    VECTOR_SPURIOUS = 0xFF,     // fausse alerte de l'APIC
};

// Ce que entry.asm a empilé, du dernier au premier
struct interrupt_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error;
    uint64_t rip, cs, rflags, rsp, ss;      // empilés par le processeur
};

typedef void (*interrupt_handler)(struct interrupt_frame *f);

void interrupts_init(void);
void interrupts_load(void);         // sur chaque autre processeur : la même IDT
void interrupts_set_handler(int vector, interrupt_handler handler);

// exceptions.c : affiche ce qui s'est passé et arrête le noyau
__attribute__((noreturn)) void exception_report(const struct interrupt_frame *f);

// Le nom d'une exception, et ce qu'une faute de page essayait de faire, pour CR2
const char *exception_name(uint64_t vector);
void exception_explain_page_fault(uint64_t error, uint64_t address);

#endif
