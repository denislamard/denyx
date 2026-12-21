// kernel/init/memory_test.c : les vérifications de make test-memory
//
// Chaque partie doit rendre toutes les pages qu'elle a prises : une seule page
// perdue arrête le noyau.
#include "init/memory_test.h"
#include "drivers/fw_cfg.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

#include <stdint.h>

#define ROUNDS  3
#define WORDS   (PAGE_SIZE / 8)
#define BLOCKS  512
#define STEPS   50000
#define ADDRESS 0x400000ull             // une adresse de programme

// Remplit la page de valeurs qui dépendent de son adresse : si deux pages
// étaient en fait la même, la vérification le verrait. Le premier mot sert à
// chaîner les pages entre elles.
static void fill(uint64_t page, uint64_t next, uint64_t round)
{
    uint64_t *w = phys_to_virt(page);
    w[0] = next;
    for (uint64_t i = 1; i < WORDS; i++)
        w[i] = (page + i) ^ round;
}

static uint64_t check(uint64_t page, uint64_t round)
{
    const uint64_t *w = phys_to_virt(page);
    for (uint64_t i = 1; i < WORDS; i++)
        if (w[i] != ((page + i) ^ round))
            panic("page %p does not keep its content", (void *)page);
    return w[0];
}

static void test_pages(void)
{
    uint64_t before = pmm_free_pages();
    for (uint64_t round = 1; round <= ROUNDS; round++) {
        uint64_t list = 0, count = 0, page;
        while ((page = pmm_alloc(1))) {
            fill(page, list, round);
            list = page;
            count++;
        }
        if (count != before || pmm_free_pages() != 0)
            panic("%lu pages allocated out of %lu", count, before);
        for (page = list; page; page = check(page, round))
            ;
        while (list) {                      // lire la suite avant de libérer
            page = list;
            list = *(uint64_t *)phys_to_virt(page);
            pmm_free(page, 1);
        }
        if (pmm_free_pages() != before)
            panic("%lu free pages instead of %lu", pmm_free_pages(), before);
    }
    kprintf("  pages: all %lu allocated, checked and freed %d times\n", before, ROUNDS);
}

// Des nombres quelconques, mais les mêmes à chaque essai
static uint32_t random(void)
{
    static uint32_t x = 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static void test_heap(void)
{
    static struct { uint8_t *address; uint32_t size; } blocks[BLOCKS];
    uint64_t before = pmm_free_pages();

    for (int step = 0; step < STEPS + BLOCKS; step++) {
        int i = step < STEPS ? (int)(random() % BLOCKS) : step - STEPS;
        uint8_t *a = blocks[i].address;
        if (a) {                            // vérifier, puis libérer
            for (uint32_t n = 0; n < blocks[i].size; n++)
                if (a[n] != (uint8_t)i)
                    panic("heap block %p does not keep its content", (void *)a);
            kfree(a);
            blocks[i].address = 0;
        } else if (step < STEPS) {          // surtout des petites tailles
            uint32_t size = random() % (random() % 16 ? 600 : 20000);
            a = kmalloc(size);
            if (!a || (uint64_t)a % 16)
                panic("kmalloc(%u) returned %p", size, (void *)a);
            memset(a, i, size);
            blocks[i].address = a;
            blocks[i].size = size;
        }
    }
    if (kmalloc(~0ull) || kmalloc(1ull << 50))
        panic("kmalloc accepted an impossible size");
    if (pmm_free_pages() != before)
        panic("the heap lost %lu pages", before - pmm_free_pages());
    kprintf("  heap: %d random kmalloc and kfree\n", STEPS);
}

// La même adresse virtuelle doit désigner une page différente dans chaque
// espace d'adressage
static void test_spaces(void)
{
    uint64_t before = pmm_free_pages(), space[2];
    volatile uint64_t *p = (volatile uint64_t *)ADDRESS;

    for (int i = 0; i < 2; i++) {
        uint64_t page = pmm_alloc(1);
        space[i] = vmm_new_space();
        if (!page || !space[i] || !vmm_map(space[i], ADDRESS, page, MAP_WRITE | MAP_USER))
            panic("cannot create an address space");
        vmm_switch(space[i]);
        *p = 100 + i;
    }
    for (int i = 0; i < 2; i++) {
        vmm_switch(space[i]);
        if (*p != (uint64_t)(100 + i))
            panic("the address spaces are not separate");
    }
    pmm_free(vmm_unmap(space[1], ADDRESS), 1);
    vmm_switch(vmm_kernel_space());
    vmm_free_space(space[0]);
    vmm_free_space(space[1]);
    if (pmm_free_pages() != before)
        panic("the address spaces lost %lu pages", before - pmm_free_pages());
    kprintf("  address spaces: 2 created, separate, then freed\n");
}

void memory_test(void)
{
    char option[8];
    if (!fw_cfg_read("opt/denyx/memtest", option, sizeof(option)))
        return;
    kprintf("\nmemory test\n");
    test_heap();
    test_spaces();
    test_pages();
    kprintf("memory test passed\n");
}
