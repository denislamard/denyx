// boot/memory.c : allocation, carte mémoire et départ du firmware
#include "loader.h"

// Le compilateur peut appeler ces deux fonctions de lui-même, par exemple
// pour copier une structure : sans bibliothèque C, c'est à nous de les écrire.
void *memset(void *dest, int byte, size_t n)
{
    uint8_t *d = dest;
    while (n--)
        *d++ = (uint8_t)byte;
    return dest;
}

void *memcpy(void *dest, const void *src, size_t n)
{
    uint8_t *d = dest;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
    return dest;
}

uint64_t alloc_pages(uint64_t pages)
{
    uint64_t address = 0;
    EFI_STATUS s = bs->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &address);
    if (EFI_ERROR(s))
        fail(u"out of memory", s);
    memset((void *)address, 0, pages * PAGE_SIZE);
    return address;
}

// ── La carte mémoire ──
// Le firmware décrit toute la mémoire physique sous forme de zones typées.
static uint8_t *memory_map;
static UINTN map_capacity, map_size, map_key, map_stride;

// Le pas entre deux descripteurs est donné par le firmware : il peut être
// plus grand que sizeof(EFI_MEMORY_DESCRIPTOR), donc pas de memory_map[i].
static EFI_MEMORY_DESCRIPTOR *descriptor(UINTN position)
{
    return (EFI_MEMORY_DESCRIPTOR *)(memory_map + position);
}

static EFI_STATUS read_memory_map(void)
{
    uint32_t version;
    map_size = map_capacity;
    return bs->GetMemoryMap(&map_size, memory_map, &map_key, &map_stride, &version);
}

static int is_ram(uint32_t type)
{
    switch (type) {
    case EfiLoaderCode: case EfiLoaderData:
    case EfiBootServicesCode: case EfiBootServicesData:
    case EfiRuntimeServicesCode: case EfiRuntimeServicesData:
    case EfiConventionalMemory:
    case EfiACPIReclaimMemory: case EfiACPIMemoryNVS:
        return 1;
    default:
        return 0;
    }
}

// Première lecture de la carte : réserve le tampon et renvoie l'adresse où
// finit la RAM, pour savoir jusqu'où aller dans les tables de pages.
uint64_t end_of_ram(void)
{
    EFI_STATUS s = read_memory_map();       // capacité 0 : donne la taille
    if (s != EFI_BUFFER_TOO_SMALL)
        fail(u"cannot read the memory map", s);
    // De la marge : chaque allocation peut couper une zone en deux, et on ne
    // pourra plus agrandir le tampon au moment de quitter le firmware.
    map_capacity = map_size + 64 * map_stride;
    if (EFI_ERROR(s = bs->AllocatePool(EfiLoaderData, map_capacity, (void **)&memory_map))
            || EFI_ERROR(s = read_memory_map()))
        fail(u"cannot read the memory map", s);

    uint64_t end = 0, free_pages = 0;
    for (UINTN p = 0; p < map_size; p += map_stride) {
        EFI_MEMORY_DESCRIPTOR *d = descriptor(p);
        uint64_t f = d->PhysicalStart + d->NumberOfPages * PAGE_SIZE;
        if (is_ram(d->Type) && f > end)
            end = f;
        if (d->Type == EfiConventionalMemory)
            free_pages += d->NumberOfPages;
    }
    print(u"memory:   ");
    print_size(free_pages * PAGE_SIZE);
    print(u" free, RAM ends at ");
    print_hex(end);
    print(u"\r\n");
    return end;
}

// Traduit un type UEFI dans les quatre types de bootinfo.h
static uint64_t convert_type(uint32_t type)
{
    switch (type) {
    case EfiConventionalMemory:
    case EfiBootServicesCode: case EfiBootServicesData:
        return MEM_FREE;                // le firmware n'en a plus besoin
    case EfiLoaderCode: case EfiLoaderData:
        return MEM_LOADER;
    case EfiACPIReclaimMemory:
        return MEM_ACPI;
    default:
        return MEM_RESERVED;
    }
}

// ExitBootServices : le firmware se retire et nous laisse la machine. Il faut
// lui donner la « clé » de la carte mémoire la plus récente, pour prouver
// qu'on sait ce qui est occupé. S'il a modifié la mémoire entre-temps, il
// refuse : on relit la carte et on recommence.
void exit_firmware(struct boot_info *bi)
{
    // Le tableau pour le noyau se réserve AVANT : une allocation changerait
    // la carte. Au pire, une zone par descripteur.
    struct memory_region *z = (struct memory_region *)
        alloc_pages(TO_PAGES(map_capacity / map_stride * sizeof(*z)));

    // À partir d'ici, plus aucun affichage ni allocation
    EFI_STATUS s = EFI_LOAD_ERROR;
    for (int attempt = 0; attempt < 8 && EFI_ERROR(s); attempt++) {
        s = read_memory_map();
        if (!EFI_ERROR(s))
            s = bs->ExitBootServices(image, map_key);
    }
    // Après un refus, l'affichage n'est plus garanti : on tente quand même
    if (EFI_ERROR(s))
        fail(u"the firmware refuses to exit", s);

    // Le firmware est parti : on coupe les interruptions, car ses fonctions
    // de traitement vont disparaître.
    __asm__ volatile ("cli");

    uint64_t n = 0;
    for (UINTN p = 0; p < map_size; p += map_stride) {
        EFI_MEMORY_DESCRIPTOR *d = descriptor(p);
        uint64_t type = convert_type(d->Type);
        // Deux zones voisines de même type n'en font qu'une
        if (n && z[n - 1].type == type
                && z[n - 1].base + z[n - 1].pages * PAGE_SIZE == d->PhysicalStart) {
            z[n - 1].pages += d->NumberOfPages;
            continue;
        }
        z[n].base = d->PhysicalStart;
        z[n].pages = d->NumberOfPages;
        z[n].type = type;
        n++;
    }
    bi->regions = (uint64_t)z;
    bi->region_count = n;
}
