// kernel/arch/x86_64/user_mode.c : ce que le processeur fait pour le ring 3
#include "arch/x86_64/user_mode.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/gdt.h"
#include "lib/memory.h"

#define MSR_STAR    0xC0000081          // les segments de syscall et de sysret
#define MSR_LSTAR   0xC0000082          // où saute syscall
#define MSR_FMASK   0xC0000084          // les bits de RFLAGS qu'il met à 0
#define MSR_KERNEL_GS_BASE 0xC0000102   // le GS que swapgs échange
#define EFER_SCE    (1ull << 0)         // l'instruction syscall est permise

#define CR0_MP      (1ull << 1)
#define CR0_EM      (1ull << 2)
#define CR0_TS      (1ull << 3)
#define CR4_OSFXSR  (1ull << 9)         // SSE permis, avec fxsave
#define CR4_OSXMMEXCPT (1ull << 10)
#define CR4_UMIP    (1ull << 11)        // cache au ring 3 l'adresse de nos tables
#define CR4_FSGSBASE (1ull << 16)       // le ring 3 pourrait changer GS
#define CR4_OSXSAVE (1ull << 18)        // AVX, que fxsave ne garde pas
#define CR4_SMEP    (1ull << 20)
#define CR4_SMAP    (1ull << 21)

// TF, IF, DF, NT et AC : pas à pas, interruptions, sens des copies...
#define FLAGS_OFF   (1ull << 8 | 1ull << 9 | 1ull << 10 | 1ull << 14 | 1ull << 18)

extern void syscall_entry(void);        // entry.asm

int user_mode_smep, user_mode_smap;

static void cpuid(uint32_t leaf, uint32_t r[4])
{
    __asm__ volatile ("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3])
                      : "a"(leaf), "c"(0));
}

void user_mode_init_cpu(void)
{
    // syscall prend CS = 0x08 et SS = 0x10. sysret prend SS = base + 8 et
    // CS = base + 16, avec base = 0x10 : d'où l'ordre de la GDT.
    wrmsr(MSR_STAR, (uint64_t)(KERNEL_DS | 3) << 48 | (uint64_t)KERNEL_CS << 32);
    wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);
    wrmsr(MSR_FMASK, FLAGS_OFF);
    wrmsr(MSR_KERNEL_GS_BASE, 0);
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_SCE);

    uint32_t r[4], features[4] = { 0 };
    cpuid(0, r);
    if (r[0] >= 7)
        cpuid(7, features);
    write_cr0((read_cr0() | CR0_MP) & ~(CR0_EM | CR0_TS));
    uint64_t cr4 = (read_cr4() | CR4_OSFXSR | CR4_OSXMMEXCPT) & ~(CR4_OSXSAVE | CR4_FSGSBASE);
    if (features[1] & 1u << 7)
        cr4 |= CR4_SMEP;
    if (features[1] & 1u << 20)
        cr4 |= CR4_SMAP;
    if (features[2] & 1u << 2)
        cr4 |= CR4_UMIP;
    write_cr4(cr4);
    user_mode_smep = (cr4 & CR4_SMEP) != 0;
    user_mode_smap = (cr4 & CR4_SMAP) != 0;
}

void user_mode_protect(void)
{
    if (user_mode_smap)
        __asm__ volatile ("clac" : : : "cc");
}

void fpu_reset(void *area)
{
    memset(area, 0, FPU_SIZE);
    *(uint16_t *)area = 0x37F;                      // x87 : aucune exception
    *(uint32_t *)((uint8_t *)area + 24) = 0x1F80;   // SSE : aucune non plus
}
