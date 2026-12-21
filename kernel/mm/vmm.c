// kernel/mm/vmm.c : les tables de pages du noyau
//
// Une adresse virtuelle se découpe en quatre numéros de 9 bits, un par niveau
// de tables, et une position dans la page (voir boot/paging.c) :
//   [ PML4 : 9 ][ PDPT : 9 ][ PD : 9 ][ PT : 9 ][ position : 12 ]
#include "mm/vmm.h"
#include "arch/x86_64/smp.h"
#include "arch/x86_64/cpu.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/pmm.h"
#include "sync/spinlock.h"

#define PRESENT      (1ull << 0)
#define WRITABLE     (1ull << 1)
#define USER         (1ull << 2)        // accessible en ring 3
#define GROUPED      (1ull << 3)        // écritures regroupées, pour l'écran
#define NO_CACHE     (1ull << 4)        // pour les registres d'un périphérique
#define HUGE_PAGE    (1ull << 7)        // page de 2 Mo
#define NO_EXEC      (1ull << 63)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull
#define SIZE_2M      (2ull << 20)
#define SIZE_4G      (4ull << 30)
#define UPPER_HALF   256                // 1re entrée de PML4 du côté du noyau

#define EFER_NXE     (1ull << 11)

// Une pile et sa page de garde, l'une derrière l'autre
#define STACK_SLOT   (KERNEL_STACK_SIZE + PAGE_SIZE)
#define STACK_PAGES  (KERNEL_STACK_SIZE / PAGE_SIZE)
#define MAX_STACKS   4096

// Les limites des segments du noyau, posées par kernel.ld
extern uint8_t kernel_text_end[], kernel_rodata_end[], kernel_end[];

uint64_t direct_offset;
static uint64_t kernel_space;
static struct spinlock lock;            // protège les tables de pages
static uint64_t no_exec;                // NO_EXEC, ou 0 si le CPU ne sait pas
static uint8_t stack_used[MAX_STACKS];
static uint64_t stack_count;            // emplacements déjà utilisés une fois

static uint64_t new_table(void)
{
    uint64_t t = pmm_alloc(1);
    if (t)
        memset(phys_to_virt(t), 0, PAGE_SIZE);
    return t;
}

static int index_at(uint64_t virt, int level)       // 4 = PML4 ... 1 = PT
{
    return virt >> (12 + 9 * (level - 1)) & 511;
}

// L'entrée qui décrit `virt` dans la table du niveau demandé : 1 pour une page
// de 4 Ko, 2 pour une page de 2 Mo. Avec `create`, fabrique les tables qui
// manquent. Renvoie 0 si on ne peut pas aller jusque-là.
static uint64_t *find_entry(uint64_t space, uint64_t virt, int level, int create)
{
    uint64_t *table = phys_to_virt(space);
    for (int l = 4; l > level; l--) {
        uint64_t *e = &table[index_at(virt, l)];
        if (!(*e & PRESENT)) {
            uint64_t t = create ? new_table() : 0;
            if (!t)
                return 0;
            // Les vrais droits sont donnés au dernier niveau. Mais le ring 3
            // doit être permis à chaque niveau, donc seulement en bas.
            *e = t | PRESENT | WRITABLE | (virt < DIRECT_BASE ? USER : 0);
        } else if (*e & HUGE_PAGE)
            return 0;
        table = phys_to_virt(*e & ADDRESS_MASK);
    }
    return &table[index_at(virt, level)];
}

// Le processeur retient les traductions récentes (dans son TLB), même après la
// modification de la table. Quand on retire une page, il faut donc la faire
// oublier à chaque processeur : c'est le « TLB shootdown ».
struct page_range {
    uint64_t virt, count;
};

static void flush_here(void *argument)
{
    const struct page_range *r = argument;
    for (uint64_t i = 0; i < r->count; i++)
        __asm__ volatile ("invlpg (%0)" : : "r"(r->virt + i * PAGE_SIZE) : "memory");
}

static void flush_everywhere(uint64_t virt, uint64_t count)
{
    struct page_range r = { virt, count };
    smp_call_all(flush_here, &r);
}

// Retire une page de la table, et renvoie ce qu'elle désignait. Le verrou doit
// être pris. Il reste à appeler flush_everywhere, une fois le verrou rendu.
static uint64_t remove_page(uint64_t space, uint64_t virt)
{
    uint64_t *e = find_entry(space, virt, 1, 0);
    if (!e || !(*e & PRESENT))
        panic("vmm_unmap: %p is not mapped", (void *)virt);
    uint64_t phys = *e & ADDRESS_MASK;
    *e = 0;
    return phys;
}

// ── La correspondance directe ──
// Par pages de 2 Mo. Le type de cache reste celui que le firmware a choisi
// pour chaque zone (registres MTRR) : pas de cache pour les périphériques.
static void map_direct(uint64_t phys, uint64_t size)
{
    uint64_t end = phys + size;
    if (end < phys || end > DEVICES_BASE - DIRECT_BASE)
        panic("physical address %p is too high", (void *)phys);
    for (uint64_t x = phys & ~(SIZE_2M - 1); x < end; x += SIZE_2M) {
        uint64_t *e = find_entry(kernel_space, DIRECT_BASE + x, 2, 1);
        if (!e)
            panic("out of memory for the page tables");
        if (!(*e & PRESENT))
            *e = x | PRESENT | WRITABLE | HUGE_PAGE | no_exec;
    }
}

// L'écran est sur la carte graphique, loin du processeur. Sans cache, chaque pixel y part
// tout seul, et défiler se voit. Avec GROUPED (« write-combining »), le processeur réunit
// les pixels voisins et les envoie ensemble, des dizaines de fois plus vite. Le bit
// choisit la 2e ligne d'un petit tableau, le PAT, où il faut d'abord écrire ce type.
static void group_screen_writes(uint64_t phys, uint64_t size)
{
    for (uint64_t x = phys & ~(SIZE_2M - 1); x < phys + size; x += SIZE_2M)
        *find_entry(kernel_space, DIRECT_BASE + x, 2, 0) |= GROUPED;
}

void vmm_init_cpu(void)
{
    const uint64_t write_combining = 1;
    wrmsr(MSR_PAT, (rdmsr(MSR_PAT) & ~0xFF00ull) | write_combining << 8);
}

void *vmm_map_physical(uint64_t phys, uint64_t size)
{
    uint64_t flags = spin_lock(&lock);
    map_direct(phys, size);
    spin_unlock(&lock, flags);
    return phys_to_virt(phys);
}

// Une page de 4 Ko. Le verrou doit être pris, sauf au démarrage.
static int map_page(uint64_t space, uint64_t virt, uint64_t phys, int rights)
{
    uint64_t *e = find_entry(space, virt, 1, 1);
    if (!e)
        return 0;
    if (*e & PRESENT)
        panic("vmm_map: %p is already mapped", (void *)virt);
    *e = phys | PRESENT | (rights & MAP_WRITE ? WRITABLE : 0)
       | (rights & MAP_USER ? USER : 0) | (rights & MAP_NO_CACHE ? NO_CACHE : 0)
       | (rights & MAP_EXEC ? 0 : no_exec);
    return 1;
}

volatile void *vmm_map_device(uint64_t phys, uint64_t size)
{
    static uint64_t next = DEVICES_BASE;
    uint64_t flags = spin_lock(&lock);
    uint64_t virt = next + phys % PAGE_SIZE;
    uint64_t end = phys + size;
    for (uint64_t x = phys - phys % PAGE_SIZE; x < end; x += PAGE_SIZE, next += PAGE_SIZE)
        if (!map_page(kernel_space, next, x, MAP_WRITE | MAP_NO_CACHE))
            panic("out of memory for the page tables");
    spin_unlock(&lock, flags);
    return (volatile void *)virt;
}

// ── Le démarrage ──
static void map_kernel(const struct boot_info *bi)
{
    for (uint64_t i = 0; i < bi->kernel_pages; i++) {
        uint64_t virt = KERNEL_BASE + i * PAGE_SIZE;
        int rights = virt < (uint64_t)kernel_text_end ? MAP_EXEC
                   : virt < (uint64_t)kernel_rodata_end ? 0 : MAP_WRITE;
        if (!map_page(kernel_space, virt, bi->kernel_phys + i * PAGE_SIZE, rights))
            panic("out of memory for the page tables");
    }
}

void vmm_init(const struct boot_info *bi)
{
    if (rdmsr(MSR_EFER) & EFER_NXE)         // activé par le chargeur
        no_exec = NO_EXEC;
    if ((uint64_t)kernel_end > KERNEL_BASE + bi->kernel_pages * PAGE_SIZE)
        panic("the loader did not load the whole kernel");

    // Les 256 tables de la moitié haute sont créées d'avance (1 Mo). Chaque
    // espace d'adressage en recopie la liste une fois pour toutes : ce que le
    // noyau ajoute ensuite dans ces tables est visible partout.
    kernel_space = new_table();
    uint64_t *pml4 = phys_to_virt(kernel_space);
    for (int i = UPPER_HALF; kernel_space && i < 512; i++) {
        uint64_t t = new_table();
        if (!t)
            panic("out of memory for the page tables");
        pml4[i] = t | PRESENT | WRITABLE;
    }
    if (!kernel_space)
        panic("out of memory for the page tables");

    // Toute la RAM, et au moins 4 Go : les registres du matériel sont dessous
    const struct memory_region *z = phys_to_virt(bi->regions);
    uint64_t end = SIZE_4G;
    for (uint64_t i = 0; i < bi->region_count; i++)
        if (z[i].type != MEM_RESERVED && z[i].base + z[i].pages * PAGE_SIZE > end)
            end = z[i].base + z[i].pages * PAGE_SIZE;
    map_direct(0, end);
    if (bi->format != PIXEL_NONE) {
        map_direct(bi->screen, (uint64_t)bi->pitch * bi->height);
        group_screen_writes(bi->screen, (uint64_t)bi->pitch * bi->height);
    }
    map_kernel(bi);

    // Garder pour l'instant la moitié basse du chargeur
    memcpy(pml4, phys_to_virt(read_cr3() & ADDRESS_MASK), UPPER_HALF * 8);
    vmm_init_cpu();
    // Le firmware a pu marquer des pages « globales », que le processeur garde
    // en mémoire quand on change de tables. Couper CR4.PGE les fait oublier.
    write_cr4(read_cr4() & ~CR4_PGE);
    vmm_switch(kernel_space);
    direct_offset = DIRECT_BASE;
}

void vmm_drop_identity(void)
{
    memset(phys_to_virt(kernel_space), 0, UPPER_HALF * 8);
    vmm_switch(kernel_space);               // oublier les anciennes traductions
}

// ── Les piles du noyau ──
// Une pile descend. Si elle déborde, elle touche la page juste en dessous :
// on n'y met rien, pour provoquer une faute au lieu d'abîmer d'autres données.
uint64_t vmm_new_stack(void)
{
    uint64_t pages[STACK_PAGES];
    for (uint64_t i = 0; i < STACK_PAGES; i++)
        if (!(pages[i] = pmm_alloc(1))) {
            while (i-- > 0)
                pmm_free(pages[i], 1);
            return 0;
        }
    uint64_t flags = spin_lock(&lock);
    uint64_t slot = 0;
    while (slot < MAX_STACKS && stack_used[slot])
        slot++;
    if (slot == MAX_STACKS)
        panic("too many kernel stacks");
    stack_used[slot] = 1;
    if (slot >= stack_count)
        stack_count = slot + 1;
    uint64_t bottom = STACKS_BASE + slot * STACK_SLOT + PAGE_SIZE;
    for (uint64_t i = 0; i < STACK_PAGES; i++)
        if (!map_page(kernel_space, bottom + i * PAGE_SIZE, pages[i], MAP_WRITE))
            panic("out of memory for a kernel stack");
    spin_unlock(&lock, flags);
    return bottom + KERNEL_STACK_SIZE;
}

void vmm_free_stack(uint64_t top)
{
    uint64_t pages[STACK_PAGES], bottom = top - KERNEL_STACK_SIZE;

    uint64_t flags = spin_lock(&lock);
    for (uint64_t i = 0; i < STACK_PAGES; i++)
        pages[i] = remove_page(kernel_space, bottom + i * PAGE_SIZE);
    spin_unlock(&lock, flags);

    // Dans cet ordre : personne ne doit recevoir ces pages, ni cet emplacement,
    // tant qu'un processeur se souvient de l'ancienne pile
    flush_everywhere(bottom, STACK_PAGES);
    for (uint64_t i = 0; i < STACK_PAGES; i++)
        pmm_free(pages[i], 1);
    flags = spin_lock(&lock);
    stack_used[(bottom - STACKS_BASE) / STACK_SLOT] = 0;
    spin_unlock(&lock, flags);
}

int vmm_is_stack_guard(uint64_t virt)
{
    return virt >= STACKS_BASE && virt < STACKS_BASE + stack_count * STACK_SLOT
        && (virt - STACKS_BASE) % STACK_SLOT < PAGE_SIZE;
}

// ── Les espaces d'adressage ──
uint64_t vmm_kernel_space(void)
{
    return kernel_space;
}

uint64_t vmm_new_space(void)
{
    uint64_t space = new_table();
    if (space)
        memcpy((uint64_t *)phys_to_virt(space) + UPPER_HALF,
               (uint64_t *)phys_to_virt(kernel_space) + UPPER_HALF, UPPER_HALF * 8);
    return space;
}

// CR3 contient l'adresse de la PML4 en service. L'écrire fait aussi oublier
// au processeur les traductions qu'il avait retenues (le TLB).
void vmm_switch(uint64_t space)
{
    write_cr3(space);
}

// Libère ce que désigne une table, puis la table elle-même
static void free_table(uint64_t table, int level, int entries)
{
    uint64_t *e = phys_to_virt(table);
    for (int i = 0; i < entries; i++) {
        if (!(e[i] & PRESENT))
            continue;
        if (level > 1)
            free_table(e[i] & ADDRESS_MASK, level - 1, 512);
        else
            pmm_free(e[i] & ADDRESS_MASK, 1);
    }
    pmm_free(table, 1);
}

void vmm_free_space(uint64_t space)
{
    if (space == kernel_space || space == (read_cr3() & ADDRESS_MASK))
        panic("vmm_free_space: this address space is in use");
    free_table(space, 4, UPPER_HALF);       // la moitié haute est partagée
}

int vmm_map(uint64_t space, uint64_t virt, uint64_t phys, int rights)
{
    uint64_t flags = spin_lock(&lock);
    int ok = map_page(space, virt, phys, rights);
    spin_unlock(&lock, flags);
    return ok;
}

uint64_t vmm_unmap(uint64_t space, uint64_t virt)
{
    uint64_t flags = spin_lock(&lock);
    uint64_t phys = remove_page(space, virt);
    spin_unlock(&lock, flags);
    flush_everywhere(virt, 1);
    return phys;
}

// ── L'espace d'un programme ──
uint64_t vmm_find(uint64_t space, uint64_t virt, int *rights)
{
    const uint64_t *e = find_entry(space, virt, 1, 0);
    if (!e || !(*e & PRESENT))
        return 0;
    *rights = (*e & WRITABLE ? MAP_WRITE : 0) | (*e & USER ? MAP_USER : 0)
            | (*e & NO_EXEC ? 0 : MAP_EXEC);
    return *e & ADDRESS_MASK;
}

// Les tables sont recopiées, mais pas les pages. Plus personne n'a le droit d'y écrire :
// le premier qui essaie fait une faute, et memory_touch lui donne alors sa copie. Une
// copie à moitié faite reste une table valable : vmm_free_space sait la rendre.
static int share_table(uint64_t from, uint64_t to, int level, int entries)
{
    uint64_t *old = phys_to_virt(from), *new = phys_to_virt(to);
    for (int i = 0; i < entries; i++) {
        if (!(old[i] & PRESENT))
            continue;
        if (level == 1) {
            old[i] &= ~WRITABLE;
            pmm_share(old[i] & ADDRESS_MASK);
            new[i] = old[i];
            continue;
        }
        uint64_t table = pmm_alloc_user();
        if (!table)
            return 0;
        new[i] = table | (old[i] & ~ADDRESS_MASK);
        if (!share_table(old[i] & ADDRESS_MASK, table, level - 1, 512))
            return 0;
    }
    return 1;
}

uint64_t vmm_share_space(uint64_t space)
{
    uint64_t copy = vmm_new_space();
    int ok = copy && share_table(space, copy, 4, UPPER_HALF);
    vmm_switch(space);                      // oublier qu'on pouvait écrire
    if (copy && !ok)
        vmm_free_space(copy);
    return ok ? copy : 0;
}

// Les autres processeurs n'ont rien retenu de cet espace : changer de thread recharge
// CR3, ce qui leur fait tout oublier. Il suffit donc de prévenir celui-ci.
static void forget_page(uint64_t virt)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

static uint64_t entry_rights(int rights)
{
    return PRESENT | (rights & MAP_WRITE ? WRITABLE : 0) | (rights & MAP_USER ? USER : 0)
         | (rights & MAP_EXEC ? 0 : no_exec);
}

// La prochaine page présente à partir de *virt, ou 0. Passe d'un coup les tables qui
// manquent : une zone peut être immense et presque vide.
static uint64_t *next_page(uint64_t space, uint64_t *virt, uint64_t end)
{
    while (*virt < end) {
        uint64_t *table = phys_to_virt(space);
        int level = 4;
        while (level > 1 && table[index_at(*virt, level)] & PRESENT)
            table = phys_to_virt(table[index_at(*virt, level--)] & ADDRESS_MASK);
        uint64_t *e = &table[index_at(*virt, level)];
        if (level == 1 && *e & PRESENT)
            return e;
        uint64_t size = 1ull << (12 + 9 * (level - 1));
        *virt = (*virt / size + 1) * size;
    }
    return 0;
}

void vmm_set_page(uint64_t space, uint64_t virt, uint64_t phys, int rights)
{
    *find_entry(space, virt, 1, 0) = phys | entry_rights(rights);
    forget_page(virt);
}

void vmm_protect(uint64_t space, uint64_t start, uint64_t end, int rights)
{
    uint64_t *e;
    for (uint64_t virt = start; (e = next_page(space, &virt, end)); virt += PAGE_SIZE) {
        *e = (*e & ADDRESS_MASK) | entry_rights(rights);
        forget_page(virt);
    }
}

uint64_t vmm_clear(uint64_t space, uint64_t start, uint64_t end)
{
    uint64_t count = 0, *e;
    for (uint64_t virt = start; (e = next_page(space, &virt, end)); virt += PAGE_SIZE) {
        uint64_t phys = *e & ADDRESS_MASK;
        *e = 0;
        forget_page(virt);
        pmm_free(phys, 1);
        count++;
    }
    return count;
}
