// kernel/acpi/acpi.h : trouver les tables ACPI
#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

// Toutes les tables commencent ainsi
struct acpi_header {
    char signature[4];
    uint32_t length;                // en octets, en-tête compris
    uint8_t revision, checksum;
    char oem_id[6], oem_table_id[8];
    uint32_t oem_revision, creator_id, creator_revision;
} __attribute__((packed));

// Vérifie la racine. Renvoie 0 si les tables sont absentes ou abîmées.
int acpi_init(uint64_t rsdp);

// Cherche une table par sa signature de 4 lettres ("APIC", "HPET"...)
const void *acpi_find(const char *signature);

#endif
