// common/bootinfo.h : ce que le chargeur transmet au noyau
//
// Une fois le firmware parti, le noyau ne peut plus rien lui demander : tout
// ce qu'il doit savoir de la machine est rangé ici par le chargeur.
//
// Ce fichier est compilé deux fois, par clang pour le chargeur (format
// Windows) et par gcc pour le noyau (ELF). On n'utilise donc que des types de
// taille fixe : « long », par exemple, n'a pas la même taille des deux côtés.
#ifndef BOOTINFO_H
#define BOOTINFO_H

#include <stdint.h>

#define BOOTINFO_MAGIC 0x4F464E4949464F53ull    // « SOFIINFO » en mémoire

// Une zone de mémoire physique
enum {
    MEM_FREE    = 1,    // utilisable tout de suite
    MEM_LOADER = 2,     // noyau, tables de pages, pile, boot_info : en service
    MEM_ACPI     = 3,   // tables ACPI : libre une fois qu'on les a lues
    MEM_RESERVED  = 4,  // firmware ou matériel : ne jamais y toucher
};

struct memory_region {
    uint64_t base;      // adresse physique
    uint64_t pages;     // nombre de pages de 4 Ko
    uint64_t type;      // MEM_...
};

enum { PIXEL_NONE = 0, PIXEL_BGRX = 1, PIXEL_RGBX = 2 };

struct boot_info {
    uint64_t magic;

    // Carte mémoire : tableau de struct memory_region
    uint64_t regions, region_count;

    // Écran : un pixel = 4 octets, la ligne y commence à screen + y * pitch
    uint64_t screen;            // adresse du premier pixel
    uint32_t width, height;     // en pixels
    uint32_t pitch;             // octets entre deux lignes
    uint32_t format;            // PIXEL_... (PIXEL_NONE = pas d'écran)

    uint64_t rsdp;              // racine des tables ACPI, 0 si absente

    // Où le noyau a été placé en mémoire physique
    uint64_t kernel_phys, kernel_pages;
};

_Static_assert(sizeof(struct memory_region) == 24, "memory_region: wrong size");
_Static_assert(sizeof(struct boot_info) == 72, "boot_info: wrong size");

#endif
