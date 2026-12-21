// kernel/arch/x86_64/gdt.c : la GDT du noyau et sa TSS
//
// En 64 bits, les segments ne découpent plus la mémoire. La GDT sert encore à
// deux choses : dire que le code est en 64 bits, et désigner la TSS.
//
// La TSS contient des adresses de piles. Quand une exception grave survient,
// la pile courante est peut-être la cause du problème : le processeur ne
// pourrait rien y écrire et redémarrerait la machine (« triple faute »). On
// lui donne donc des piles de secours pour les cas les plus graves.
//
// Chaque processeur a sa propre TSS : deux d'entre eux peuvent avoir une
// exception en même temps, et il leur faut des piles différentes.
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/smp.h"

#define TSS_SELECTOR 0x28
#define MSR_GS_BASE  0xC0000101

_Static_assert(sizeof(struct tss) == 104, "tss: wrong size");

void gdt_init(struct cpu *cpu, uint8_t *stacks)
{
    struct tss *tss = &cpu->tss;
    uint64_t *gdt = cpu->gdt;

    for (int i = 0; i < EMERGENCY_STACKS; i++)      // une pile descend : on
        tss->ist[i] = (uint64_t)stacks + (i + 1) * EMERGENCY_STACK_SIZE; // donne sa fin
    tss->io_map = sizeof(*tss);     // pas de carte des ports autorisés

    uint64_t base = (uint64_t)tss, limit = sizeof(*tss) - 1;
    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFFull;     // 0x08 : code 64 bits du noyau
    gdt[2] = 0x00CF92000000FFFFull;     // 0x10 : données du noyau
    gdt[3] = 0x00CFF2000000FFFFull;     // 0x18 : données du ring 3
    gdt[4] = 0x00AFFA000000FFFFull;     // 0x20 : code 64 bits du ring 3
    // Le descripteur de la TSS occupe deux cases
    gdt[5] = limit | (base & 0xFFFFFF) << 16 | 0x89ull << 40 | (base >> 24 & 0xFF) << 56;
    gdt[6] = base >> 32;

    struct { uint16_t limit; uint64_t base; } __attribute__((packed))
        gdtr = { sizeof(cpu->gdt) - 1, (uint64_t)gdt };
    __asm__ volatile (
        "lgdt %[gdtr]\n\t"
        "mov %[ds], %%ds\n\t"
        "mov %[ds], %%es\n\t"
        "mov %[ds], %%fs\n\t"
        "mov %[ds], %%gs\n\t"
        "mov %[ds], %%ss\n\t"
        "pushq %[cs]\n\t"           // CS ne change que par un saut lointain
        "lea 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n"
        "1:\n\t"
        "ltr %w[tss]"
        : : [gdtr] "m"(gdtr), [ds] "r"(KERNEL_DS), [cs] "i"(KERNEL_CS), [tss] "r"(TSS_SELECTOR)
        : "rax", "memory");

    // Après le chargement de GS, qui remet cette adresse à 0 (voir this_cpu)
    wrmsr(MSR_GS_BASE, (uint64_t)cpu);
}
