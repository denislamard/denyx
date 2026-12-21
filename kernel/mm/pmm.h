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

// Une page remplie de zéros pour un programme. Refusée (0) quand il reste peu de
// mémoire : le noyau doit garder de quoi travailler.
#define PMM_RESERVE 1024ull         // 4 Mo
uint64_t pmm_alloc_user(void);

// Une page peut servir à plusieurs programmes. pmm_share compte un utilisateur de plus,
// et pmm_free un de moins : la page n'est libre qu'après le dernier.
void pmm_share(uint64_t page);
int pmm_is_shared(uint64_t page);
// Une nouvelle page au même contenu, ou 0
uint64_t pmm_copy_page(uint64_t page);

uint64_t pmm_free_pages(void);      // pages libres en ce moment
uint64_t pmm_total_pages(void);     // ... et juste après pmm_init

// Une page libre sous 1 Mo, que pmm_alloc ne donne jamais : elle sert à
// réveiller les autres processeurs. 0 s'il n'y en a pas.
uint64_t pmm_low_page(void);

#endif
