// kernel/arch/x86_64/lapic.c : l'APIC local
//
// Chaque processeur a son APIC local : il reçoit les interruptions et les
// présente au processeur, une à la fois. Il contient aussi un timer.
//
// Il existe deux façons de lui parler :
//   xAPIC   ses registres sont en mémoire, en général à 0xFEE00000
//   x2APIC  ses registres sont des MSR (obligatoire sur des PC récents)
// On garde le mode choisi par le firmware : revenir en arrière peut être
// interdit.
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

#define MSR_APIC_BASE  0x1B
#define BASE_X2APIC    (1ull << 10)
#define BASE_ENABLED   (1ull << 11)
#define BASE_ADDRESS   0x000FFFFFFFFFF000ull
#define MSR_X2APIC     0x800

#define REG_ID         0x020
#define REG_PRIORITY   0x080
#define REG_EOI        0x0B0
#define REG_SPURIOUS   0x0F0
#define REG_COMMAND    0x300            // envoyer un message (ICR)
#define REG_TARGET     0x310
#define REG_LVT_TIMER  0x320
#define REG_LVT_LINT0  0x350
#define REG_LVT_ERROR  0x370
#define REG_TIMER_INIT 0x380
#define REG_TIMER_NOW  0x390
#define REG_TIMER_DIV  0x3E0

#define SOFT_ENABLE    (1u << 8)
#define MASKED         (1u << 16)
#define PERIODIC       (1u << 17)
#define DIVIDE_BY_16   3

// Les messages. ASSERT est obligatoire, sauf cas anciens.
#define ASSERT         (1u << 14)
#define SEND_NMI       (4u << 8 | ASSERT)
#define SEND_INIT      (5u << 8 | ASSERT)
#define SEND_STARTUP   (6u << 8 | ASSERT)
#define ALL_OTHERS     (3u << 18)           // tous sauf moi
#define PENDING        (1u << 12)           // message pas encore parti

static volatile uint8_t *regs;      // 0 = mode x2APIC

static uint32_t reg_read(uint32_t reg)
{
    if (regs)
        return *(volatile uint32_t *)(regs + reg);
    return (uint32_t)rdmsr(MSR_X2APIC + (reg >> 4));
}

static void reg_write(uint32_t reg, uint32_t v)
{
    if (regs)
        *(volatile uint32_t *)(regs + reg) = v;
    else
        wrmsr(MSR_X2APIC + (reg >> 4), v);
}

static void set_up(void)
{
    // Le firmware a laissé ses propres réglages : on coupe ses sources
    reg_write(REG_LVT_TIMER, MASKED);
    reg_write(REG_LVT_LINT0, MASKED);       // l'ancien PIC passait par là
    reg_write(REG_LVT_ERROR, MASKED);
    reg_write(REG_PRIORITY, 0);             // accepter toutes les priorités
    reg_write(REG_SPURIOUS, SOFT_ENABLE | VECTOR_SPURIOUS);
}

void lapic_init(void)
{
    uint64_t base = rdmsr(MSR_APIC_BASE);
    if (!(base & BASE_ENABLED)) {
        base |= BASE_ENABLED;
        wrmsr(MSR_APIC_BASE, base);
    }
    regs = base & BASE_X2APIC ? 0 : vmm_map_physical(base & BASE_ADDRESS, PAGE_SIZE);
    set_up();
}

// Tous les APIC locaux ont la même adresse : chaque processeur y trouve le
// sien. Il faut seulement les mettre dans le même mode que le premier.
void lapic_enable(void)
{
    uint64_t base = rdmsr(MSR_APIC_BASE) | BASE_ENABLED;
    wrmsr(MSR_APIC_BASE, base);
    if (!regs)
        wrmsr(MSR_APIC_BASE, base | BASE_X2APIC);
    set_up();
}

uint32_t lapic_id(void)
{
    uint32_t id = reg_read(REG_ID);
    return regs ? id >> 24 : id;
}

int lapic_is_x2apic(void)
{
    return !regs;
}

void lapic_end_of_interrupt(void)
{
    reg_write(REG_EOI, 0);
}

static void send(uint32_t target, uint32_t command)
{
    if (!regs) {                            // x2APIC : un seul registre
        wrmsr(MSR_X2APIC + (REG_COMMAND >> 4), (uint64_t)target << 32 | command);
        return;
    }
    // Deux registres : une interruption entre les deux pourrait tout mélanger
    uint64_t flags = interrupts_save();
    reg_write(REG_TARGET, target << 24);
    reg_write(REG_COMMAND, command);        // cette écriture déclenche l'envoi
    for (int i = 0; i < 1000000 && reg_read(REG_COMMAND) & PENDING; i++)
        cpu_pause();
    interrupts_restore(flags);
}

void lapic_send_init(uint32_t apic_id)
{
    send(apic_id, SEND_INIT);
}

void lapic_send_startup(uint32_t apic_id, uint64_t page)
{
    send(apic_id, SEND_STARTUP | (uint32_t)(page >> 12));
}

void lapic_send_nmi_to_others(void)
{
    send(0, SEND_NMI | ALL_OTHERS);
}

void lapic_send_interrupt(uint32_t apic_id, int vector)
{
    send(apic_id, ASSERT | (uint32_t)vector);
}

void lapic_send_interrupt_to_others(int vector)
{
    send(0, ASSERT | ALL_OTHERS | (uint32_t)vector);
}

void lapic_timer_start_count(void)
{
    reg_write(REG_LVT_TIMER, MASKED | VECTOR_TIMER);
    reg_write(REG_TIMER_DIV, DIVIDE_BY_16);
    reg_write(REG_TIMER_INIT, 0xFFFFFFFF);
}

uint32_t lapic_timer_elapsed(void)
{
    return 0xFFFFFFFF - reg_read(REG_TIMER_NOW);
}

void lapic_timer_start_periodic(uint32_t count)
{
    reg_write(REG_TIMER_DIV, DIVIDE_BY_16);
    reg_write(REG_LVT_TIMER, PERIODIC | VECTOR_TIMER);
    reg_write(REG_TIMER_INIT, count);
}
