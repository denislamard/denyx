// kernel/arch/x86_64/smp.c : réveiller les autres processeurs
//
// À l'allumage, un seul processeur travaille, le BSP. Les autres (AP) dorment.
// Pour en réveiller un, on lui envoie deux messages par l'APIC local :
//   INIT  remets-toi à zéro et attends
//   SIPI  démarre à telle page, sous 1 Mo (Startup Inter-Processor Interrupt)
// Il exécute alors trampoline.asm, puis cpu_main ci-dessous.
#include "arch/x86_64/smp.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/timer.h"
#include "arch/x86_64/user_mode.h"
#include "drivers/clock.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "sched/scheduler.h"
#include "sync/mutex.h"

#define VECTOR_NMI 2
#define EFER_LME   (1u << 8)            // mode long
#define EFER_NXE   (1u << 11)           // bit « interdit d'exécuter »
#define WAIT_MS    200                  // patience pour chaque processeur

// Les valeurs que trampoline.asm attend, dans le même ordre
struct trampoline_data {
    uint64_t stack, cpu, entry;
    uint32_t cr3, efer;
};

extern const uint8_t trampoline_start[], trampoline_data[], trampoline_end[];

static struct cpu boot_cpu;
static uint8_t boot_stacks[EMERGENCY_STACKS][EMERGENCY_STACK_SIZE] __attribute__((aligned(16)));

struct cpu *cpus[MAX_CPUS] = { &boot_cpu };
int cpu_online_count = 1;

void smp_init_boot_cpu(void)
{
    boot_cpu.self = &boot_cpu;
    boot_cpu.online = 1;
    gdt_init(&boot_cpu, boot_stacks[0]);
}

// L'entrée en C d'un processeur réveillé
__attribute__((noreturn)) static void cpu_main(struct cpu *cpu, uint8_t *stacks)
{
    vmm_init_cpu();
    vmm_switch(vmm_kernel_space());     // quitter les tables provisoires
    gdt_init(cpu, stacks);
    interrupts_load();
    lapic_enable();
    user_mode_init_cpu();
    sched_init_cpu();
    timer_start();
    interrupts_enable();
    __atomic_store_n(&cpu->online, 1, __ATOMIC_RELEASE);

    // Ce code est maintenant le thread de repos du processeur : le timer et
    // l'ordonnanceur l'interrompent quand il y a un thread à exécuter
    for (;;)
        cpu_wait();
}

// Le trampoline ne passe qu'un argument. Les piles de secours sont rangées
// juste après la struct cpu, dans les mêmes pages (voir new_cpu).
__attribute__((noreturn)) static void cpu_entry(struct cpu *cpu)
{
    cpu_main(cpu, (uint8_t *)cpu + PAGE_SIZE);
}
_Static_assert(sizeof(struct cpu) <= PAGE_SIZE, "struct cpu: too big");

static struct cpu *new_cpu(uint32_t apic_id)
{
    uint64_t pages = 1 + EMERGENCY_STACKS * EMERGENCY_STACK_SIZE / PAGE_SIZE;
    uint64_t phys = pmm_alloc(pages);
    if (!phys)
        panic("out of memory for a processor");
    struct cpu *cpu = phys_to_virt(phys);
    memset(cpu, 0, pages * PAGE_SIZE);
    cpu->self = cpu;
    cpu->number = (uint32_t)cpu_online_count;
    cpu->apic_id = apic_id;
    return cpu;
}

static int wait_online(const struct cpu *cpu, int ms)
{
    while (ms-- > 0) {
        clock_wait_ms(1);
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
            return 1;
    }
    return 0;
}

static int start_cpu(uint32_t apic_id, uint64_t page, struct trampoline_data *data)
{
    struct cpu *cpu = new_cpu(apic_id);
    data->stack = vmm_new_stack();
    if (!data->stack)
        panic("out of memory for a processor");
    data->cpu = (uint64_t)cpu;

    // Les délais sont ceux d'Intel. Le second SIPI sert si le premier s'est
    // perdu ; un processeur déjà réveillé l'ignore.
    lapic_send_init(apic_id);
    clock_wait_ms(10);
    lapic_send_startup(apic_id, page);
    if (!wait_online(cpu, WAIT_MS / 2)) {
        lapic_send_startup(apic_id, page);
        if (!wait_online(cpu, WAIT_MS / 2)) {
            // Le remettre à zéro : s'il se réveillait plus tard, il prendrait
            // la pile du processeur suivant
            lapic_send_init(apic_id);
            return 0;
        }
    }
    cpus[cpu_online_count++] = cpu;
    return 1;
}

static int stopping;                // smp_stop_others est en cours

// Un processeur arrête les autres par une NMI, l'interruption que
// rien ne peut couper, quand il plante ou pour éteindre le PC. Toute autre NMI signale une panne du matériel.
static void on_nmi(struct interrupt_frame *f)
{
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE))
        cpu_halt();
    exception_report(f);
}

static void on_call(struct interrupt_frame *f);

int smp_start_others(void)
{
    boot_cpu.apic_id = lapic_id();
    interrupts_set_handler(VECTOR_NMI, on_nmi);
    interrupts_set_handler(VECTOR_CALL, on_call);
    if (madt.cpu_count <= 1)
        return 0;

    uint64_t page = pmm_low_page();
    if (!page) {
        kprintf("  no free memory below 1 MB to wake the others\n");
        return madt.cpu_count - 1;
    }

    // Au moment où la pagination démarre, le processeur est encore dans la page
    // basse : des tables provisoires la rendent accessible à la même adresse.
    // CR3 est chargé en 32 bits, donc la PML4 doit être sous 4 Go.
    uint64_t space = vmm_new_space();
    if (!space || space >> 32 || !vmm_map(space, page, page, MAP_WRITE | MAP_EXEC))
        panic("cannot prepare the trampoline page tables");

    uint8_t *code = phys_to_virt(page);
    memcpy(code, trampoline_start, trampoline_end - trampoline_start);
    struct trampoline_data *data = (void *)(code + (trampoline_data - trampoline_start));
    data->entry = (uint64_t)cpu_entry;
    data->cr3 = (uint32_t)space;
    data->efer = EFER_LME | (rdmsr(MSR_EFER) & EFER_NXE);

    int failed = 0;
    for (int i = 0; i < madt.cpu_count; i++) {
        uint32_t id = madt.cpu_ids[i];
        if (id == boot_cpu.apic_id)
            continue;
        // En mode xAPIC, un destinataire tient sur 8 bits (255 = tous)
        if ((id >= 255 && !lapic_is_x2apic()) || !start_cpu(id, page, data)) {
            kprintf("  processor with APIC ID %u does not answer\n", id);
            failed++;
        }
    }
    vmm_unmap(space, page);
    vmm_free_space(space);
    return failed;
}

// ── Appeler une fonction sur tous les processeurs ──
static struct mutex call_mutex;         // un seul appel à la fois
static void (*call_function)(void *);
static void *call_argument;
static int call_remaining;              // processeurs qui n'ont pas fini

static void on_call(struct interrupt_frame *f)
{
    (void)f;
    call_function(call_argument);
    __atomic_fetch_sub(&call_remaining, 1, __ATOMIC_RELEASE);
}

void smp_call_all(void (*function)(void *), void *argument)
{
    if (cpu_online_count == 1) {
        function(argument);
        return;
    }
    if (!interrupts_enabled())
        panic("smp_call_all: interrupts are disabled");

    mutex_lock(&call_mutex);
    call_function = function;
    call_argument = argument;
    call_remaining = cpu_online_count - 1;
    // Interruptions coupées : ce thread ne doit pas changer de processeur entre
    // son propre appel et l'envoi « à tous les autres »
    uint64_t flags = interrupts_save();
    function(argument);
    lapic_send_interrupt_to_others(VECTOR_CALL);
    interrupts_restore(flags);
    while (__atomic_load_n(&call_remaining, __ATOMIC_ACQUIRE))
        cpu_pause();
    mutex_unlock(&call_mutex);
}

void smp_stop_others(void)
{
    __atomic_store_n(&stopping, 1, __ATOMIC_RELEASE);
    if (cpu_online_count > 1)
        lapic_send_nmi_to_others();
}
