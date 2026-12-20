// boot/paging.c : nos tables de pages, notre GDT, et le saut au noyau
//
// Une adresse virtuelle de 48 bits se lit comme quatre numéros de 9 bits et
// une position dans la page :
//   [ PML4 : 9 ][ PDPT : 9 ][ PD : 9 ][ PT : 9 ][ position : 12 ]
// Chaque niveau est une table de 512 entrées, qui donne l'adresse physique de
// la table suivante. Une entrée du niveau PD peut aussi désigner directement
// une « grande page » de 2 Mo, ce qui évite le dernier niveau.
#include "loader.h"

#define PRESENT      (1ull << 0)
#define WRITABLE     (1ull << 1)
#define HUGE_PAGE    (1ull << 7)      // page de 2 Mo
#define NO_EXEC      (1ull << 63)         // NX : interdit d'exécuter
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull
#define SIZE_2M      (2ull << 20)

static uint64_t *pml4;
static uint64_t no_exec;                // NO_EXEC, ou 0 si le CPU ne sait pas

static void cpuid(uint32_t leaf, uint32_t *a, uint32_t *d)
{
    uint32_t b, c;
    __asm__ volatile ("cpuid" : "=a"(*a), "=b"(b), "=c"(c), "=d"(*d) : "a"(leaf), "c"(0));
}

void init_paging(void)
{
    // Avec 5 niveaux de tables (bit LA57 de CR4), nos 4 niveaux ne seraient
    // pas compris. Aucun PC courant ne démarre ainsi, mais autant le dire.
    uint64_t cr4;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    if (cr4 & (1ull << 12))
        fail(u"5-level paging is not supported", EFI_UNSUPPORTED);

    uint32_t a, d;
    cpuid(0x80000000, &a, &d);
    if (a >= 0x80000001) {
        cpuid(0x80000001, &a, &d);
        if (d & (1u << 20))
            no_exec = NO_EXEC;
    }
    pml4 = (uint64_t *)alloc_pages(1);
}

// La table désignée par une entrée, créée si elle n'existe pas encore
static uint64_t *next_table(uint64_t *entry)
{
    if (!(*entry & PRESENT))
        *entry = alloc_pages(1) | PRESENT | WRITABLE;
    return (uint64_t *)(*entry & ADDRESS_MASK);
}

static uint64_t *pd_table(uint64_t virt)
{
    uint64_t *pdpt = next_table(&pml4[virt >> 39 & 511]);
    return next_table(&pdpt[virt >> 30 & 511]);
}

// Le noyau : pages de 4 Ko avec des droits précis. Son code ne peut pas être
// modifié, et ses données ne peuvent pas être exécutées.
void map_kernel(uint64_t virt, uint64_t phys, uint64_t pages, int perms)
{
    for (uint64_t i = 0; i < pages; i++, virt += PAGE_SIZE, phys += PAGE_SIZE) {
        uint64_t *pt = next_table(&pd_table(virt)[virt >> 21 & 511]);
        pt[virt >> 12 & 511] = phys | PRESENT
            | (perms & P_WRITE ? WRITABLE : 0)
            | (perms & P_EXEC ? 0 : no_exec);
    }
}

// L'identité : adresse virtuelle = adresse physique, par pages de 2 Mo. Le
// chargeur continue ainsi de tourner quand on change de tables, et le noyau
// peut lire boot_info, l'écran et les tables ACPI.
void map_identity(uint64_t start, uint64_t end)
{
    for (uint64_t x = start & ~(SIZE_2M - 1); x < end; x += SIZE_2M)
        pd_table(x)[x >> 21 & 511] = x | PRESENT | WRITABLE | HUGE_PAGE;
}

// La GDT du firmware est dans une mémoire qui va être recyclée : on met la
// nôtre. En 64 bits, il n'en reste que deux descripteurs utiles.
static uint64_t gdt[3] = {
    0,
    0x00AF9A000000FFFFull,              // 0x08 : code 64 bits
    0x00CF92000000FFFFull,              // 0x10 : données
};

void jump_to_kernel(uint64_t entry, struct boot_info *bi, uint64_t stack_top)
{
    struct { uint16_t limit; uint64_t base; } __attribute__((packed))
        gdtr = { sizeof(gdt) - 1, (uint64_t)gdt };

    // EFER.NXE : sans lui, le bit NO_EXEC est une erreur dans nos tables
    if (no_exec) {
        uint32_t low, high;
        __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(0xC0000080));
        __asm__ volatile ("wrmsr" : : "a"(low | 1u << 11), "d"(high), "c"(0xC0000080));
    }
    // CR0.WP : la protection en écriture vaut aussi pour le noyau lui-même
    uint64_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | 1ull << 16));

    __asm__ volatile (
        "mov %[cr3], %%cr3\n\t"         // nos tables de pages
        "lgdt %[gdtr]\n\t"
        "mov $0x10, %%eax\n\t"
        "mov %%eax, %%ds\n\t"
        "mov %%eax, %%es\n\t"
        "mov %%eax, %%fs\n\t"
        "mov %%eax, %%gs\n\t"
        "mov %%eax, %%ss\n\t"
        "mov %[stack], %%rsp\n\t"       // la pile du noyau
        "xor %%ebp, %%ebp\n\t"
        "pushq $0\n\t"                  // fausse adresse de retour de kmain
        "pushq $0x08\n\t"               // CS ne se charge que par un saut
        "pushq %[entry]\n\t"            // « lointain » : on simule un retour
        "lretq"
        // RDI = 1er argument dans la convention du noyau (celle de Linux),
        // alors que le chargeur suit celle de Microsoft (RCX)
        : : [cr3] "r"(pml4), [gdtr] "m"(gdtr), [stack] "d"(stack_top),
            [entry] "c"(entry), "D"(bi)
        : "rax", "memory");
    __builtin_unreachable();
}
