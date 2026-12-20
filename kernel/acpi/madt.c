// kernel/acpi/madt.c : lire la MADT (signature « APIC »)
//
// Après un début fixe, la table est une suite d'éléments de tailles
// différentes. Chacun commence par son type et sa longueur.
#include "acpi/madt.h"
#include "acpi/acpi.h"
#include "lib/memory.h"

struct madt_table {
    struct acpi_header header;
    uint32_t lapic_address, flags;  // flags, bit 0 : l'ancien PIC existe
} __attribute__((packed));

enum { TYPE_LAPIC = 0, TYPE_IOAPIC = 1, TYPE_OVERRIDE = 2, TYPE_X2APIC = 9 };

struct madt_info madt;

static uint32_t read32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

// Les options d'un processeur. Bit 0 : il est présent et utilisable. Bit 1 (si
// le bit 0 est à 0) : il est absent, mais peut être ajouté machine allumée. Aucun
// des deux : l'élément ne sert à rien, le firmware l'a seulement laissé là.
static void add_cpu(uint32_t id, uint32_t flags)
{
    if (!(flags & 1)) {
        madt.cpu_spare_count += flags >> 1 & 1;
        return;
    }
    // Certains firmwares décrivent le même processeur deux fois (types 0 et 9)
    for (int i = 0; i < madt.cpu_count; i++)
        if (madt.cpu_ids[i] == id)
            return;
    if (madt.cpu_count < MAX_CPUS)
        madt.cpu_ids[madt.cpu_count++] = id;
}

static void add_ioapic(const uint8_t *e)
{
    if (madt.ioapic_count < MAX_IOAPICS)
        madt.ioapics[madt.ioapic_count++] = (struct madt_ioapic){
            .address = read32(e + 4), .gsi_base = read32(e + 8),
        };
}

static void add_override(const uint8_t *e)
{
    // e[8] : polarité sur 2 bits (3 = active à 0), puis déclenchement (3 =
    // par niveau). Les autres valeurs donnent le réglage ISA habituel.
    if (madt.override_count < MAX_OVERRIDES)
        madt.overrides[madt.override_count++] = (struct madt_override){
            .irq = e[3], .gsi = read32(e + 4),
            .active_low = (e[8] & 3) == 3, .level = (e[8] >> 2 & 3) == 3,
        };
}

int madt_init(void)
{
    const struct madt_table *t = acpi_find("APIC");
    if (!t || t->header.length < sizeof(*t))
        return 0;
    madt.has_pic = t->flags & 1;

    const uint8_t *e = (const uint8_t *)(t + 1);
    const uint8_t *end = (const uint8_t *)t + t->header.length;
    while (e + 2 <= end && e[1] >= 2 && e + e[1] <= end) {
        uint8_t type = e[0], length = e[1];
        if (type == TYPE_LAPIC && length >= 8)
            add_cpu(e[3], read32(e + 4));
        else if (type == TYPE_X2APIC && length >= 16)
            add_cpu(read32(e + 4), read32(e + 8));
        else if (type == TYPE_IOAPIC && length >= 12)
            add_ioapic(e);
        else if (type == TYPE_OVERRIDE && length >= 10)
            add_override(e);
        e += length;
    }
    return 1;
}
