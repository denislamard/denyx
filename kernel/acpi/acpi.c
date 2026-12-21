// kernel/acpi/acpi.c : trouver les tables ACPI
//
// Le firmware décrit le matériel dans des tables. Le RSDP (donné par le
// chargeur) désigne une table des matières, XSDT ou RSDT, qui contient les
// adresses de toutes les autres :
//   RSDP -> XSDT -> MADT (processeurs et APIC), HPET, FADT...
// La somme de tous les octets d'une table vaut 0 : c'est le contrôle.
#include "acpi/acpi.h"
#include "lib/memory.h"
#include "mm/vmm.h"

struct rsdp {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt;                  // ACPI 1 : adresses sur 32 bits
    uint32_t length;                // la suite existe depuis ACPI 2
    uint64_t xsdt;                  // adresses sur 64 bits
    uint8_t checksum2, reserved[3];
} __attribute__((packed));

static const struct acpi_header *root;
static uint32_t entry_size;         // 8 pour la XSDT, 4 pour la RSDT

static int same(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int checksum_ok(const void *table, uint32_t length)
{
    const uint8_t *p = table;
    uint8_t sum = 0;
    while (length--)
        sum += *p++;
    return sum == 0;
}

static int table_ok(const struct acpi_header *t)
{
    return t && t->length >= sizeof(*t) && checksum_ok(t, t->length);
}

// Les tables se désignent par des adresses physiques. Leur longueur est dans
// leur en-tête : il faut pouvoir le lire avant de connaître la taille totale.
static const struct acpi_header *map_table(uint64_t phys)
{
    if (!phys)
        return 0;
    const struct acpi_header *t = vmm_map_physical(phys, sizeof(*t));
    return vmm_map_physical(phys, t->length);
}

int acpi_init(uint64_t address)
{
    if (!address)
        return 0;
    const struct rsdp *r = vmm_map_physical(address, sizeof(*r));
    if ( !same(r->signature, "RSD PTR ", 8) || !checksum_ok(r, 20))
        return 0;
    if (r->revision >= 2 && r->xsdt) {
        root = map_table(r->xsdt);
        entry_size = 8;
    } else {
        root = map_table(r->rsdt);
        entry_size = 4;
    }
    if (!table_ok(root))
        root = 0;
    return root != 0;
}

const void *acpi_find(const char *signature)
{
    return acpi_find_next(signature, 0);
}

const void *acpi_find_next(const char *signature, int n)
{
    if (!root)
        return 0;
    const uint8_t *entry = (const uint8_t *)(root + 1);
    const uint8_t *end = (const uint8_t *)root + root->length;
    for (; entry + entry_size <= end; entry += entry_size) {
        uint64_t address = 0;       // les adresses ne sont pas alignées
        memcpy(&address, entry, entry_size);
        const struct acpi_header *t = map_table(address);
        if (t && same(t->signature, signature, 4) && table_ok(t) && n-- == 0)
            return t;
    }
    return 0;
}

const struct acpi_header *acpi_dsdt(void)
{
    const struct acpi_header *fadt = acpi_find("FACP");
    uint64_t address = 0;
    if (fadt && fadt->length >= 148)            // l'adresse sur 64 bits, si elle existe
        memcpy(&address, (const uint8_t *)fadt + 140, 8);
    if (!address && fadt && fadt->length >= 44)
        memcpy(&address, (const uint8_t *)fadt + 40, 4);
    const struct acpi_header *t = map_table(address);
    return t && same(t->signature, "DSDT", 4) && table_ok(t) ? t : 0;
}
