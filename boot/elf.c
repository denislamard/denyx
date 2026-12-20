// boot/elf.c : placer en mémoire un noyau au format ELF
//
// Un ELF exécutable contient une liste de « segments » à charger. Chacun dit :
// prends filesz octets à tel endroit du fichier, mets-les à telle adresse
// virtuelle, complète avec des zéros jusqu'à memsz (c'est le .bss), et donne
// à ces pages tels droits (lecture, écriture, exécution).
//
// Le fichier peut être abîmé : on vérifie chaque taille avant de s'en servir.
#include "loader.h"

struct elf_header {
    uint8_t  ident[16];             // 0x7F 'E' 'L' 'F', 2 = 64 bits, 1 = petit-boutiste
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;   // point d'entrée, position des segments
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct elf_segment {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
};

#define ET_EXEC   2
#define EM_X86_64 62
#define PT_LOAD   1
#define PF_X      1
#define PF_W      2

static void check(int ok, const CHAR16 *what)
{
    if (!ok)
        fail(what, EFI_LOAD_ERROR);
}

uint64_t load_kernel(const uint8_t *elf, uint64_t size, struct boot_info *bi)
{
    const struct elf_header *e = (const void *)elf;
    check(size >= sizeof(*e) && e->ident[0] == 0x7F && e->ident[1] == 'E'
             && e->ident[2] == 'L' && e->ident[3] == 'F', u"the kernel is not an ELF file");
    check(e->ident[4] == 2 && e->ident[5] == 1 && e->type == ET_EXEC
             && e->machine == EM_X86_64, u"the kernel is not an x86-64 executable");
    check(e->phentsize == sizeof(struct elf_segment) && e->phoff <= size
             && e->phnum <= (size - e->phoff) / sizeof(struct elf_segment),
             u"corrupt kernel (segment list)");
    const struct elf_segment *seg = (const void *)(elf + e->phoff);

    // 1er passage : vérifier, et trouver la fin du noyau. Comme on compte
    // depuis KERNEL_VIRT, les calculs ne peuvent pas déborder.
    uint64_t extent = 0;
    int entry_ok = 0;
    for (int i = 0; i < e->phnum; i++) {
        const struct elf_segment *p = &seg[i];
        if (p->type != PT_LOAD || p->memsz == 0)
            continue;
        check(p->offset <= size && p->filesz <= size - p->offset
                 && p->filesz <= p->memsz, u"corrupt kernel (segment size)");
        check(p->vaddr >= KERNEL_VIRT && p->vaddr % PAGE_SIZE == 0
                 && p->memsz <= -p->vaddr, u"corrupt kernel (segment address)");
        uint64_t end = p->vaddr - KERNEL_VIRT + p->memsz;
        if (end > extent)
            extent = end;
        if ((p->flags & PF_X) && e->entry >= p->vaddr && e->entry - p->vaddr < p->memsz)
            entry_ok = 1;
    }
    check(entry_ok, u"corrupt kernel (entry point)");

    // Un seul bloc de mémoire physique, où que le firmware ait de la place :
    // les tables de pages feront croire au noyau qu'il est à KERNEL_VIRT.
    bi->kernel_pages = TO_PAGES(extent);
    bi->kernel_phys = alloc_pages(bi->kernel_pages);

    // 2e passage : copier chaque segment et donner ses droits à ses pages.
    // Le .bss est déjà à zéro, car alloc_pages efface la mémoire.
    for (int i = 0; i < e->phnum; i++) {
        const struct elf_segment *p = &seg[i];
        if (p->type != PT_LOAD || p->memsz == 0)
            continue;
        uint64_t phys = bi->kernel_phys + (p->vaddr - KERNEL_VIRT);
        memcpy((void *)phys, elf + p->offset, p->filesz);
        map_kernel(p->vaddr, phys, TO_PAGES(p->memsz),
                     (p->flags & PF_W ? P_WRITE : 0) | (p->flags & PF_X ? P_EXEC : 0));
    }
    return e->entry;
}
