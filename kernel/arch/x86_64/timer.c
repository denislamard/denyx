// kernel/arch/x86_64/timer.c : le timer, qui bat TIMER_HZ fois par seconde
//
// Le timer de l'APIC est précis, mais sa vitesse change d'un PC à l'autre et
// rien ne la donne de façon sûre. On la mesure : combien d'unités compte-t-il
// pendant 50 ms d'une horloge dont on connaît la vitesse ?
#include "arch/x86_64/timer.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/smp.h"
#include "drivers/clock.h"
#include "lib/kprintf.h"
#include "lib/units.h"
#include "proc/process.h"
#include "sched/scheduler.h"

#define MEASURE_MS 50

static uint32_t units_per_tick;

// Appelée sur le processeur dont le timer a battu : chacun a son compteur
static void on_tick(struct interrupt_frame *f)
{
    (void)f;
    struct cpu *cpu = this_cpu();
    __atomic_store_n(&cpu->ticks, cpu->ticks + 1, __ATOMIC_RELAXED);
    if (cpu->number == 0)
        signal_tick();
    sched_tick();
}

void timer_init(void)
{
    lapic_timer_start_count();
    clock_wait_ms(MEASURE_MS);
    uint64_t per_second = (uint64_t)lapic_timer_elapsed() * 1000 / MEASURE_MS;
    uint64_t count = per_second / TIMER_HZ;
    if (count == 0 || count > 0xFFFFFFFF)
        panic("APIC timer: impossible speed (%lu per second)", per_second);

    interrupts_set_handler(VECTOR_TIMER, on_tick);
    units_per_tick = (uint32_t)count;
    timer_start();
    kprintf("  APIC timer: ");
    print_frequency(per_second);
    kprintf(", %d ticks per second\n", TIMER_HZ);
}

void timer_start(void)
{
    lapic_timer_start_periodic(units_per_tick);
}

uint64_t timer_ticks(void)
{
    return __atomic_load_n(&cpus[0]->ticks, __ATOMIC_RELAXED);
}
