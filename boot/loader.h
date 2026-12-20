// boot/loader.h : ce que les fichiers du chargeur partagent
#ifndef LOADER_H
#define LOADER_H

#include "efi.h"
#include "bootinfo.h"

#define PAGE_SIZE   4096ull
#define TO_PAGES(n) (((n) + PAGE_SIZE - 1) / PAGE_SIZE)  // arrondi vers le haut

// Le noyau est relié pour cette adresse virtuelle : les 2 derniers Go de
// l'espace d'adressage. Le bas reste ainsi libre pour les programmes.
#define KERNEL_VIRT    0xFFFFFFFF80000000ull

// Les données fournies par le firmware à l'entrée (main.c)
extern EFI_HANDLE image;
extern EFI_SYSTEM_TABLE *st;
extern EFI_BOOT_SERVICES *bs;

// console.c : affichage et arrêt sur erreur
void print(const CHAR16 *text);
void print_dec(uint64_t n);
void print_hex(uint64_t n);
void print_size(uint64_t bytes);            // « 503.6 MB »
__attribute__((noreturn)) void fail(const CHAR16 *what, EFI_STATUS s);

// memory.c : allocation, carte mémoire, départ du firmware
void *memset(void *dest, int byte, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
uint64_t alloc_pages(uint64_t pages);       // remplies de zéros
uint64_t end_of_ram(void);
void exit_firmware(struct boot_info *bi);

// file.c : lit un fichier entier de la partition EFI
void *read_file(const CHAR16 *path, uint64_t *size);

// elf.c : place le noyau en mémoire et dans les tables de pages.
// Renvoie l'adresse virtuelle de son point d'entrée.
uint64_t load_kernel(const uint8_t *elf, uint64_t size, struct boot_info *bi);

// hardware.c : écran et ACPI
void find_screen(struct boot_info *bi);
void find_acpi(struct boot_info *bi);

// paging.c
enum { P_WRITE = 1 << 1, P_EXEC = 1 << 2 };
void init_paging(void);
void map_kernel(uint64_t virt, uint64_t phys, uint64_t pages, int perms);
void map_identity(uint64_t start, uint64_t end);
__attribute__((noreturn)) void jump_to_kernel(uint64_t entry, struct boot_info *bi,
                                              uint64_t stack_top);

#endif
