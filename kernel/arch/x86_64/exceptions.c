// kernel/arch/x86_64/exceptions.c : le rapport affiché quand le noyau plante
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"
#include "console/console.h"
#include "lib/kprintf.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"

#define DOUBLE_FAULT 8
#define PAGE_FAULT   14

static const char *const names[32] = {
    [0] = "#DE divide error", [1] = "#DB debug", [2] = "NMI",
    [3] = "#BP breakpoint", [4] = "#OF overflow", [5] = "#BR bound range exceeded",
    [6] = "#UD invalid instruction", [7] = "#NM no FPU", [8] = "#DF double fault",
    [10] = "#TS invalid TSS", [11] = "#NP segment not present",
    [12] = "#SS stack fault", [13] = "#GP general protection fault",
    [14] = "#PF page fault", [16] = "#MF x87 error", [17] = "#AC misaligned access",
    [18] = "#MC machine check", [19] = "#XM SIMD error", [20] = "#VE virtualization",
    [21] = "#CP control protection",
};

const char *exception_name(uint64_t vector)
{
    return vector < 32 && names[vector] ? names[vector] : "reserved";
}

// Le code d'erreur d'une faute de page dit ce qu'on essayait de faire
void exception_explain_page_fault(uint64_t error, uint64_t address)
{
    const char *action = error & 1 << 4 ? "execute" : error & 1 << 1 ? "write" : "read";
    const char *reason = error & 1 << 0 ? "forbidden by the page rights" : "page not mapped";
    kprintf("  %s at %p: %s\n", action, (void *)address, reason);
}

void exception_report(const struct interrupt_frame *f)
{
    // Si le rapport plante à son tour, on s'arrête net au lieu de boucler
    panic_begin();

    console_set_color(RED);
    const struct thread *t = this_cpu()->current;
    kprintf("\nEXCEPTION %lu: %s (processor %u, thread %s)\n", f->vector,
            exception_name(f->vector), this_cpu()->number, t ? t->name : "none");
    console_set_color(WHITE);
    if (f->vector == PAGE_FAULT)
        exception_explain_page_fault(f->error, read_cr2());
    // Pile débordée : le processeur n'a pas pu y signaler la faute de page, ce
    // qui en fait une faute double. CR2 contient toujours l'adresse fautive.
    if (f->vector == DOUBLE_FAULT && vmm_is_stack_guard(read_cr2()))
        kprintf("  kernel stack overflow at %p\n", (void *)read_cr2());
    kprintf("  RIP %016lx  RSP %016lx  RFLAGS %08lx\n", f->rip, f->rsp, f->rflags);
    kprintf("  CS %04lx  SS %04lx  error code %lx\n\n", f->cs, f->ss, f->error);
    kprintf("  RAX %016lx  RBX %016lx  RCX %016lx\n", f->rax, f->rbx, f->rcx);
    kprintf("  RDX %016lx  RSI %016lx  RDI %016lx\n", f->rdx, f->rsi, f->rdi);
    kprintf("  RBP %016lx  R8  %016lx  R9  %016lx\n", f->rbp, f->r8, f->r9);
    kprintf("  R10 %016lx  R11 %016lx  R12 %016lx\n", f->r10, f->r11, f->r12);
    kprintf("  R13 %016lx  R14 %016lx  R15 %016lx\n", f->r13, f->r14, f->r15);
    console_set_color(RED);
    kprintf("\nThe kernel is halted.\n");
    cpu_halt();
}
