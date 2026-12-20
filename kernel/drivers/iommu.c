// kernel/drivers/iommu.c : la protection de la mémoire contre les périphériques
//
// L'IOMMU (Intel VT-d) est aux périphériques ce que les tables de pages sont
// aux programmes : elle traduit et limite les adresses qu'ils utilisent. La
// table ACPI « DMAR » donne l'adresse de chaque unité.
#include "drivers/iommu.h"
#include "acpi/acpi.h"
#include "drivers/clock.h"
#include "mm/vmm.h"

#define DMAR_HEADER     48
#define TYPE_UNIT       0               // une unité (« DRHD »)

#define REG_COMMAND     0x18
#define REG_STATUS      0x1C
#define REG_PROTECTED   0x64            // l'ancienne protection, par zones
#define TRANSLATION     (1u << 31)
#define ONE_SHOT        0x96FFFFFFu     // bits de l'état à recopier dans l'ordre
#define PROTECTED_ON    (1u << 31)
#define PROTECTED_STATE (1u << 0)

static void wait_clear(volatile uint32_t *reg, uint32_t bit)
{
    for (int ms = 0; ms < 100 && *reg & bit; ms++)
        clock_wait_ms(1);
}

static int turn_off(uint64_t address)
{
    volatile uint8_t *r = vmm_map_device(address, 4096);
    volatile uint32_t *command = (volatile uint32_t *)(r + REG_COMMAND);
    volatile uint32_t *status = (volatile uint32_t *)(r + REG_STATUS);
    volatile uint32_t *protected = (volatile uint32_t *)(r + REG_PROTECTED);
    int was_on = 0;
    if (*status == 0xFFFFFFFF)          // l'unité ne répond pas
        return 0;
    if (*status & TRANSLATION) {
        *command = *status & ONE_SHOT & ~TRANSLATION;
        wait_clear(status, TRANSLATION);
        was_on = 1;
    }
    if (*protected & PROTECTED_STATE) {
        *protected &= ~PROTECTED_ON;
        wait_clear(protected, PROTECTED_STATE);
        was_on = 1;
    }
    return was_on;
}

int iommu_turn_off(void)
{
    const uint8_t *t = acpi_find("DMAR");
    if (!t)
        return 0;
    uint32_t length = ((const struct acpi_header *)t)->length;
    int count = 0;
    // Une suite d'éléments : type (16 bits), taille (16 bits), contenu
    for (uint32_t at = DMAR_HEADER; at + 16 <= length;) {
        const uint16_t *e = (const uint16_t *)(t + at);
        if (e[0] == TYPE_UNIT)
            count += turn_off(*(const uint64_t *)(t + at + 8));
        if (e[1] < 4)
            break;
        at += e[1];
    }
    return count;
}
