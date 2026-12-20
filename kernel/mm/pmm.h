// kernel/mm/pmm.h : les pages de mémoire physique (Physical Memory Manager)
#ifndef PMM_H
#define PMM_H

#include "bootinfo.h"

#define PAGE_SIZE 4096ull

// Recense les pages libres d'après la carte mémoire du chargeur
void pmm_init(const struct boot_info *bi);

// Donne `count` pages qui se suivent, et renvoie l'adresse PHYSIQUE de la
// première, ou 0 s'il n'y a plus assez de place. Leur contenu est quelconque.
uint64_t pmm_alloc(uint64_t count);

// Rend des pages, avec le même nombre que pour les obtenir
void pmm_free(uint64_t address, uint64_t count);

uint64_t pmm_free_pages(void);      // pages libres en ce moment

// Une page libre sous 1 Mo, que pmm_alloc ne donne jamais : elle sert à
// réveiller les autres processeurs. 0 s'il n'y en a pas.
uint64_t pmm_low_page(void);

#endif
