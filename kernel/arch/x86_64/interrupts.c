// kernel/arch/x86_64/interrupts.c : l'IDT et l'aiguillage des interruptions
//
// L'IDT dit au processeur où sauter pour chacun des 256 numéros. Les 32
// premiers sont des exceptions : c'est le code en cours qui a fait une faute.
// Les autres sont des interruptions : un périphérique demande l'attention.
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/user_mode.h"
#include "lib/kprintf.h"
#include "lib/random.h"
#include "proc/process.h"
#include "sched/scheduler.h"

#define EXCEPTIONS     32
#define INTERRUPT_GATE 0x8E         // présent, niveau 0, coupe les interruptions

struct idt_entry {
    uint16_t offset_low, selector;
    uint8_t ist, type;
    uint16_t offset_mid;
    uint32_t offset_high, reserved;
};
_Static_assert(sizeof(struct idt_entry) == 16, "idt_entry: wrong size");

extern const uint64_t interrupt_entries[256];       // entry.asm
static struct idt_entry idt[256];
static interrupt_handler handlers[256];

void interrupts_init(void)
{
    for (int i = 0; i < 256; i++) {
        uint64_t a = interrupt_entries[i];
        idt[i] = (struct idt_entry){
            .offset_low = (uint16_t)a, .offset_mid = (uint16_t)(a >> 16),
            .offset_high = (uint32_t)(a >> 32),
            .selector = KERNEL_CS, .type = INTERRUPT_GATE,
        };
    }
    // Ces trois-là peuvent survenir quand la pile est inutilisable
    idt[2].ist = IST_NMI;
    idt[8].ist = IST_DOUBLE_FAULT;
    idt[18].ist = IST_MACHINE_CHECK;

    interrupts_load();
}

void interrupts_load(void)
{
    struct { uint16_t limit; uint64_t base; } __attribute__((packed))
        idtr = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(idtr));
}

void interrupts_set_handler(int vector, interrupt_handler handler)
{
    handlers[vector] = handler;
}

// Appelée par entry.asm pour chaque exception et chaque interruption
void interrupt_dispatch(struct interrupt_frame *f)
{
    // Ces trois-là utilisent une pile de secours, d'où on ne peut pas s'endormir.
    // Elles signalent une panne du noyau ou du matériel, pas du programme.
    int grave = f->vector == 2 || f->vector == 8 || f->vector == 18;
    int from_program = (f->cs & 3) && !grave;
    if (from_program)
        user_mode_protect();
    // L'instant d'une interruption ne se devine pas : du hasard pour les clés
    if (f->vector >= EXCEPTIONS)
        random_event(f->vector ^ f->rip << 8);

    if (handlers[f->vector])
        handlers[f->vector](f);
    else if (f->vector < EXCEPTIONS && from_program)
        process_fault(f);
    else if (f->vector < EXCEPTIONS)
        exception_report(f);
    else if (f->vector != VECTOR_SPURIOUS)
        kprintf("interrupt %lu ignored: no handler\n", f->vector);

    // Dire à l'APIC qu'on a fini, sinon il n'envoie plus rien. Une fausse
    // alerte ne s'acquitte pas, et une exception ne vient pas de l'APIC.
    if (f->vector >= EXCEPTIONS && f->vector != VECTOR_SPURIOUS)
        lapic_end_of_interrupt();
    if (f->vector >= EXCEPTIONS)
        sched_after_interrupt();
    if (from_program)
        process_before_user(f);
}
