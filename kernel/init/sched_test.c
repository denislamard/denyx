// kernel/init/sched_test.c : la vérification du démarrage et make test-sched
#include "init/sched_test.h"
#include "arch/x86_64/smp.h"
#include "arch/x86_64/timer.h"
#include "drivers/fw_cfg.h"
#include "lib/kprintf.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"
#include "sync/mutex.h"

#define CHECK_MS     100
#define TEST_MS      500
#define ITEMS        20000
#define MUTEX_STEPS  500
#define BATCH        64
#define BATCHES      30
#define TLB_ADDRESS  0xFFFFFE0000000000ull      // une zone du noyau inutilisée
#define TLB_ROUNDS   200

// ── Lancer des threads et les attendre ──
static struct mutex run_mutex;          // un seul run_threads à la fois
static struct spinlock run_lock;
static struct thread_queue run_done;
static void (*run_function)(int);
static int run_remaining;

static void run_one(void *argument)
{
    run_function((int)(uint64_t)argument);
    uint64_t flags = spin_lock(&run_lock);
    if (--run_remaining == 0)
        wake_one(&run_done);
    spin_unlock(&run_lock, flags);
}

void run_threads(int count, void (*function)(int))
{
    mutex_lock(&run_mutex);
    run_function = function;
    run_remaining = count;
    for (int i = 0; i < count; i++)
        thread_create("test", run_one, (void *)(uint64_t)i);
    uint64_t flags = spin_lock(&run_lock);
    while (run_remaining)
        wait_on(&run_done, &run_lock);
    spin_unlock(&run_lock, flags);
    mutex_unlock(&run_mutex);
}

// ── Des threads qui ne cèdent jamais la place ──
// Plus de threads que de processeurs : sans la préemption, les premiers
// garderaient les processeurs, et les autres resteraient à 0.
#define MAX_SPINNERS (3 * MAX_CPUS)
static volatile uint64_t progress[MAX_SPINNERS];
static volatile uint64_t stop_tick;

static void spin(int number)
{
    // Compter dans une variable à part : si tous écrivaient dans le même tableau,
    // les processeurs se gêneraient (ils s'échangent la mémoire par 64 octets)
    uint64_t n = 0;
    while (timer_ticks() < stop_tick)
        n++;
    progress[number] = n;
}

// Renvoie combien de threads ont avancé d'au moins un quart de la moyenne
static int spin_together(int count, int ms)
{
    uint64_t total = 0;
    int good = 0;
    for (int i = 0; i < count; i++)
        progress[i] = 0;
    stop_tick = timer_ticks() + (uint64_t)ms * TIMER_HZ / 1000;
    run_threads(count, spin);
    for (int i = 0; i < count; i++)
        total += progress[i];
    for (int i = 0; i < count; i++)
        good += progress[i] > 0 && progress[i] >= total / count / 4;
    return good;
}

int sched_check(void)
{
    int count = 2 * cpu_online_count;
    uint64_t moving = 0;
    spin_together(count, CHECK_MS);
    for (int i = 0; i < count; i++)
        moving += progress[i] > 0;
    kprintf("  %d busy threads on %d processors: %lu moved forward\n", count,
            cpu_online_count, moving);
    return moving == (uint64_t)count;
}

static void test_fairness(void)
{
    int count = 3 * cpu_online_count, good = spin_together(count, TEST_MS);
    if (good != count)
        panic("only %d threads out of %d got a fair share", good, count);
    kprintf("  time sharing: %d threads on %d processors, all got a fair share\n", count,
            cpu_online_count);
}

// ── Dormir ──
static void sleep_one(int number)
{
    uint32_t ms = 20 + 10 * (uint32_t)number;
    uint64_t start = timer_ticks();
    thread_sleep_ms(ms);
    uint64_t slept = (timer_ticks() - start) * 1000 / TIMER_HZ;
    if (slept < ms || slept > ms + 300)
        panic("slept %lu ms instead of %u", slept, ms);
}

static void test_sleep(void)
{
    run_threads(10, sleep_one);
    kprintf("  sleep: 10 threads woke up on time\n");
}

// ── Files d'attente : des producteurs et des consommateurs ──
// Ils se partagent un tampon de 4 cases. Plein, les uns dorment ; vide, les
// autres. Un réveil perdu bloquerait le test pour toujours.
static struct {
    struct spinlock lock;
    struct thread_queue not_empty, not_full;
    uint64_t slots[4];
    int count;
    uint64_t sum;
} buffer;

static void produce_or_consume(int number)
{
    for (uint64_t i = 1; i <= ITEMS / 4; i++) {
        uint64_t flags = spin_lock(&buffer.lock);
        if (number < 4) {
            while (buffer.count == 4)
                wait_on(&buffer.not_full, &buffer.lock);
            buffer.slots[buffer.count++] = i;
            wake_one(&buffer.not_empty);
        } else {
            while (buffer.count == 0)
                wait_on(&buffer.not_empty, &buffer.lock);
            buffer.sum += buffer.slots[--buffer.count];
            wake_one(&buffer.not_full);
        }
        spin_unlock(&buffer.lock, flags);
    }
}

static void test_wait(void)
{
    uint64_t n = ITEMS / 4, expected = 4 * (n * (n + 1) / 2);
    run_threads(8, produce_or_consume);
    if (buffer.sum != expected || buffer.count != 0)
        panic("wait queues: sum %lu instead of %lu", buffer.sum, expected);
    kprintf("  wait queues: %d items from 4 threads to 4 others\n", ITEMS);
}

// ── Mutex ── céder la place au pire moment, entre la lecture et l'écriture
static struct mutex mutex;
static volatile uint64_t shared;

static void use_mutex(int number)
{
    (void)number;
    for (int i = 0; i < MUTEX_STEPS; i++) {
        mutex_lock(&mutex);
        uint64_t v = shared;
        thread_yield();
        shared = v + 1;
        mutex_unlock(&mutex);
    }
}

static void test_mutex(void)
{
    run_threads(16, use_mutex);
    if (shared != 16 * MUTEX_STEPS)
        panic("mutex: counted %lu instead of %d", shared, 16 * MUTEX_STEPS);
    kprintf("  mutex: 16 threads counted to %lu together\n", shared);
}

// ── Faire oublier une page à tous les processeurs ──
// Une même adresse désigne une page, puis une autre. Chaque processeur doit
// lire la valeur de la nouvelle, et non celle qu'il avait retenue.
static uint64_t tlb_expected;

static void tlb_read(void *argument)
{
    (void)argument;
    uint64_t v = *(volatile uint64_t *)TLB_ADDRESS;
    if (v != tlb_expected)
        panic("processor %u still uses an old page (%lu instead of %lu)",
              this_cpu()->number, v, tlb_expected);
}

static void test_tlb(void)
{
    uint64_t pages[2] = { pmm_alloc(1), pmm_alloc(1) };
    for (int i = 0; i < TLB_ROUNDS; i++) {
        tlb_expected = (uint64_t)i;
        *(uint64_t *)phys_to_virt(pages[i % 2]) = (uint64_t)i;
        if (!vmm_map(vmm_kernel_space(), TLB_ADDRESS, pages[i % 2], MAP_WRITE))
            panic("out of memory");
        smp_call_all(tlb_read, 0);
        vmm_unmap(vmm_kernel_space(), TLB_ADDRESS);
    }
    pmm_free(pages[0], 1);
    pmm_free(pages[1], 1);
    kprintf("  page removal: seen by all processors, %d times\n", TLB_ROUNDS);
}

// ── Créer et terminer beaucoup de threads ──
static void nothing(int number)
{
    (void)number;
}

static void sleep_a_little(int number)
{
    (void)number;
    thread_sleep_ms(100);
}

static void test_exit(void)
{
    // La première série crée les tables de pages des piles, que le noyau garde.
    // Ses threads dorment, pour exister tous en même temps. Ensuite, chaque série
    // doit rendre toute sa mémoire.
    run_threads(BATCH, sleep_a_little);
    thread_sleep_ms(200);
    uint64_t before = pmm_free_pages();
    for (int i = 0; i < BATCHES; i++) {
        run_threads(BATCH, nothing);
        for (int n = 0; n < 200 && pmm_free_pages() != before; n++)
            thread_sleep_ms(5);             // laisser finir le reaper
        if (pmm_free_pages() != before)
            panic("threads: %lu free pages instead of %lu", pmm_free_pages(), before);
    }
    kprintf("  end of threads: %d created, all their memory is back\n", BATCH * BATCHES);
}

void sched_test(void)
{
    char option[8];
    if (!fw_cfg_read("opt/denyx/schedtest", option, sizeof(option)))
        return;
    kprintf("\nscheduler test\n");
    test_fairness();
    test_sleep();
    test_wait();
    test_mutex();
    test_tlb();
    test_exit();
    kprintf("scheduler test passed\n");
}
