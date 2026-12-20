// kernel/arch/x86_64/ioapic.c : l'I/O APIC
//
// Les périphériques sont branchés sur les entrées de l'I/O APIC. Une table y
// dit, pour chaque entrée, quel numéro d'interruption envoyer et à quel
// processeur. Les tables ACPI donnent l'adresse des I/O APIC.
//
// Il se commande avec deux registres en mémoire : on écrit un numéro de
// registre interne dans SELECT, puis on lit ou écrit sa valeur dans WINDOW.
#include "arch/x86_64/ioapic.h"
#include "acpi/madt.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/lapic.h"
#include "mm/vmm.h"

#define SELECT       0x00
#define WINDOW       0x10
#define REG_VERSION  1
#define REG_ENTRY(n) (0x10 + 2 * (n))       // deux registres par entrée

#define ACTIVE_LOW   (1u << 13)
#define LEVEL        (1u << 15)
#define MASKED       (1u << 16)

#define PIC1         0x20
#define PIC2         0xA0

static uint32_t reg_read(const struct madt_ioapic *io, uint32_t reg)
{
    volatile uint8_t *base = phys_to_virt(io->address);
    *(volatile uint32_t *)(base + SELECT) = reg;
    return *(volatile uint32_t *)(base + WINDOW);
}

static void reg_write(const struct madt_ioapic *io, uint32_t reg, uint32_t v)
{
    volatile uint8_t *base = phys_to_virt(io->address);
    *(volatile uint32_t *)(base + SELECT) = reg;
    *(volatile uint32_t *)(base + WINDOW) = v;
}

static uint32_t entry_count(const struct madt_ioapic *io)
{
    return (reg_read(io, REG_VERSION) >> 16 & 0xFF) + 1;
}

// L'ancien contrôleur (deux puces 8259). Même éteint, il peut envoyer une
// fausse alerte : on déplace d'abord ses numéros, qui sinon se confondraient
// avec ceux des exceptions.
static void pic_disable(void)
{
    outb(PIC1, 0x11);               // début de l'initialisation
    outb(PIC2, 0x11);
    outb(PIC1 + 1, VECTOR_PIC);     // premiers numéros
    outb(PIC2 + 1, VECTOR_PIC + 8);
    outb(PIC1 + 1, 4);              // la seconde puce est sur l'entrée 2
    outb(PIC2 + 1, 2);
    outb(PIC1 + 1, 1);              // mode 8086
    outb(PIC2 + 1, 1);
    outb(PIC1 + 1, 0xFF);           // tout couper
    outb(PIC2 + 1, 0xFF);
}

void ioapic_init(void)
{
    if (madt.has_pic)
        pic_disable();
    for (int i = 0; i < madt.ioapic_count; i++) {
        const struct madt_ioapic *io = &madt.ioapics[i];
        uint32_t count = entry_count(io);
        for (uint32_t n = 0; n < count; n++)
            reg_write(io, REG_ENTRY(n), MASKED);
    }
}

int ioapic_route_isa(uint8_t irq, uint8_t vector)
{
    // Par défaut l'entrée a le même numéro que l'IRQ ISA, mais la carte mère
    // peut l'avoir branchée ailleurs : ACPI le signale
    uint32_t gsi = irq, options = 0;
    for (int i = 0; i < madt.override_count; i++) {
        const struct madt_override *o = &madt.overrides[i];
        if (o->irq == irq) {
            gsi = o->gsi;
            options = (o->active_low ? ACTIVE_LOW : 0) | (o->level ? LEVEL : 0);
        }
    }
    for (int i = 0; i < madt.ioapic_count; i++) {
        const struct madt_ioapic *io = &madt.ioapics[i];
        if (gsi < io->gsi_base || gsi - io->gsi_base >= entry_count(io))
            continue;
        uint32_t n = gsi - io->gsi_base;
        reg_write(io, REG_ENTRY(n) + 1, lapic_id() << 24);      // destinataire
        reg_write(io, REG_ENTRY(n), options | vector);
        return 1;
    }
    return 0;
}
