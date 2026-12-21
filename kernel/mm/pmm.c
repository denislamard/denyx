// kernel/mm/pmm.c : donner et reprendre des pages de mémoire physique
//
// Un « bitmap » retient l'état de chaque page avec un seul bit : 1 = occupée,
// 0 = libre. Il coûte peu : 512 Ko pour 16 Go de RAM. Tout est marqué occupé
// au départ, puis on libère ce que la carte mémoire déclare libre : un trou ou
// une zone oubliée reste ainsi intouchable.
//
// Un verrou protège le bitmap : deux processeurs ne doivent pas recevoir la
// même page.
#include "mm/pmm.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/vmm.h"
#include "sync/spinlock.h"

// On ne donne jamais la mémoire sous 1 Mo. La page 0 aurait l'adresse 0, qui
// veut dire « échec », et le réveil des autres processeurs (SMP) aura besoin
// d'une page dans cette zone.
#define LOWEST 0x100000ull

// Où chercher cette page. Certains firmwares écrivent encore dans les premiers
// 64 Ko, et la fin de la zone appartient à l'ancien BIOS.
#define LOW_START 0x10000ull
#define LOW_END   0x90000ull

static struct spinlock lock;
static uint64_t low_page;           // voir pmm_low_page
static uint64_t bitmap_phys;        // adresse physique du bitmap, suivi de extra_users
static uint64_t page_count;         // pages suivies par le bitmap
static uint64_t free_count;
static uint64_t total_count;        // ce qu'il valait au départ
static uint64_t first_word;         // aucun bit à 0 avant ce mot de 64 bits

static uint64_t *bitmap(void)
{
    return phys_to_virt(bitmap_phys);
}

// Pour chaque page, combien d'utilisateurs en plus du premier : 0 presque toujours
static uint32_t *extra_users(void)
{
    return phys_to_virt(bitmap_phys + page_count / 8);
}

static int is_used(uint64_t page)
{
    return bitmap()[page / 64] >> page % 64 & 1;
}

static void set_used(uint64_t page)
{
    bitmap()[page / 64] |= 1ull << page % 64;
}

// La partie utilisable d'une zone, en numéros de pages. Renvoie 0 si vide.
static int usable(const struct memory_region *z, uint64_t *start, uint64_t *end)
{
    *start = (z->base < LOWEST ? LOWEST : z->base) / PAGE_SIZE;
    *end = z->base / PAGE_SIZE + z->pages;
    return z->type == MEM_FREE && *start < *end;
}

void pmm_init(const struct boot_info *bi)
{
    const struct memory_region *z = phys_to_virt(bi->regions);
    uint64_t start, end;

    for (uint64_t i = 0; i < bi->region_count && !low_page; i++) {
        start = z[i].base < LOW_START ? LOW_START : z[i].base;
        end = z[i].base + z[i].pages * PAGE_SIZE;
        if (z[i].type == MEM_FREE && start < LOW_END && start + PAGE_SIZE <= end)
            low_page = start;
    }

    for (uint64_t i = 0; i < bi->region_count; i++)
        if (usable(&z[i], &start, &end) && end > page_count)
            page_count = end;
    page_count = (page_count + 63) / 64 * 64;       // des mots entiers

    // Le bitmap doit lui-même être rangé quelque part : dans la première zone
    // libre assez grande
    uint64_t bytes = page_count / 8 + page_count * 4, bitmap_pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t i = 0; i < bi->region_count && !bitmap_phys; i++)
        if (usable(&z[i], &start, &end) && end - start >= bitmap_pages)
            bitmap_phys = start * PAGE_SIZE;
    if (!bitmap_phys)
        panic("no room for the page bitmap");

    memset(bitmap(), 0xFF, page_count / 8);
    memset(extra_users(), 0, page_count * 4);
    for (uint64_t i = 0; i < bi->region_count; i++)
        if (usable(&z[i], &start, &end))
            for (uint64_t p = start; p < end; p++)
                if (is_used(p)) {                   // zones qui se recouvrent
                    bitmap()[p / 64] &= ~(1ull << p % 64);
                    free_count++;
                }
    for (uint64_t i = 0; i < bitmap_pages; i++)
        set_used(bitmap_phys / PAGE_SIZE + i);
    free_count -= bitmap_pages;
    total_count = free_count;
}

static uint64_t alloc_locked(uint64_t count)
{
    if (count == 0 || count > free_count)
        return 0;
    // Passer d'un coup les mots dont les 64 pages sont occupées
    while (first_word < page_count / 64 && bitmap()[first_word] == ~0ull)
        first_word++;

    uint64_t run = 0;               // pages libres qui se suivent
    for (uint64_t p = first_word * 64; p < page_count; p++) {
        if (p % 64 == 0 && bitmap()[p / 64] == ~0ull) {
            run = 0;
            p += 63;
            continue;
        }
        run = is_used(p) ? 0 : run + 1;
        if (run < count)
            continue;
        uint64_t first = p + 1 - count;
        for (uint64_t i = first; i <= p; i++)
            set_used(i);
        free_count -= count;
        return first * PAGE_SIZE;
    }
    return 0;
}

uint64_t pmm_alloc(uint64_t count)
{
    uint64_t flags = spin_lock(&lock);
    uint64_t address = alloc_locked(count);
    spin_unlock(&lock, flags);
    return address;
}

void pmm_free(uint64_t address, uint64_t count)
{
    uint64_t first = address / PAGE_SIZE;
    if (address % PAGE_SIZE || address < LOWEST || first >= page_count
            || count > page_count - first)
        panic("pmm_free: invalid pages (%p, %lu)", (void *)address, count);
    uint64_t flags = spin_lock(&lock);
    for (uint64_t p = first; p < first + count; p++) {
        if (!is_used(p))
            panic("pmm_free: page %p is already free", (void *)(p * PAGE_SIZE));
        if (__atomic_load_n(&extra_users()[p], __ATOMIC_ACQUIRE)) {
            __atomic_fetch_sub(&extra_users()[p], 1, __ATOMIC_RELEASE);
            continue;
        }
        bitmap()[p / 64] &= ~(1ull << p % 64);
        free_count++;
    }
    if (first / 64 < first_word)
        first_word = first / 64;
    spin_unlock(&lock, flags);
}

uint64_t pmm_total_pages(void)
{
    return total_count;
}

uint64_t pmm_free_pages(void)
{
    return free_count;
}

uint64_t pmm_low_page(void)
{
    return low_page;
}

uint64_t pmm_alloc_user(void)
{
    uint64_t page = pmm_free_pages() > PMM_RESERVE ? pmm_alloc(1) : 0;
    if (page)
        memset(phys_to_virt(page), 0, PAGE_SIZE);
    return page;
}

void pmm_share(uint64_t page)
{
    __atomic_fetch_add(&extra_users()[page / PAGE_SIZE], 1, __ATOMIC_RELAXED);
}

int pmm_is_shared(uint64_t page)
{
    return __atomic_load_n(&extra_users()[page / PAGE_SIZE], __ATOMIC_ACQUIRE) != 0;
}

uint64_t pmm_copy_page(uint64_t page)
{
    uint64_t copy = pmm_free_pages() > PMM_RESERVE ? pmm_alloc(1) : 0;
    if (copy)
        memcpy(phys_to_virt(copy), phys_to_virt(page), PAGE_SIZE);
    return copy;
}
