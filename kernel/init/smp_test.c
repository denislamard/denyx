// kernel/init/smp_test.c : les vérifications de make test-smp
//
// Un thread par processeur : ils font la même chose en même temps, sur les mêmes
// données. Sans les verrous, les comptes seraient faux.
#include "init/smp_test.h"
#include "arch/x86_64/smp.h"
#include "drivers/fw_cfg.h"
#include "init/sched_test.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "sync/spinlock.h"

#define ADDITIONS 100000
#define STEPS     20000
#define BLOCKS    64
#define LINES     20

static struct spinlock lock;
static volatile uint64_t counter;

static void add(int number)
{
    (void)number;
    for (int i = 0; i < ADDITIONS; i++) {
        uint64_t flags = spin_lock(&lock);
        counter = counter + 1;
        spin_unlock(&lock, flags);
    }
}

static void allocate(int number)
{
    uint8_t *blocks[BLOCKS] = { 0 }, me = (uint8_t)(number + 1);
    for (int step = 0; step < STEPS + BLOCKS; step++) {
        int i = step % BLOCKS;
        uint32_t size = 16 + (uint32_t)i * 50;      // de 16 à 3166 octets
        if (blocks[i]) {
            for (uint32_t n = 0; n < size; n++)
                if (blocks[i][n] != me)
                    panic("heap block %p is used by two threads", (void *)blocks[i]);
            kfree(blocks[i]);
            blocks[i] = 0;
        } else if (step < STEPS) {
            blocks[i] = kmalloc(size);
            if (!blocks[i])
                panic("kmalloc(%u) failed", size);
            memset(blocks[i], me, size);
        }
    }
}

static void print(int number)
{
    for (int i = 0; i < LINES; i++)
        kprintf("  [thread %d, line %d of %d]\n", number, i + 1, LINES);
}

void smp_test(void)
{
    char option[8];
    if (!fw_cfg_read("opt/denyx/smptest", option, sizeof(option)))
        return;
    kprintf("\nsmp test\n");
    run_threads(cpu_online_count, print);
    run_threads(cpu_online_count, add);
    if (counter != (uint64_t)ADDITIONS * cpu_online_count)
        panic("counter: %lu instead of %lu", counter, (uint64_t)ADDITIONS * cpu_online_count);
    kprintf("  lock: %d processors counted to %lu together\n", cpu_online_count, counter);
    run_threads(cpu_online_count, allocate);
    kprintf("  heap: %d kmalloc and kfree in each thread\n", STEPS);
    kprintf("smp test passed\n");
}
