// kernel/mm/vmm.h : les adresses virtuelles (Virtual Memory Manager)
//
// L'espace d'adressage, une fois vmm_init passé :
//   0x0000000000000000  le programme en cours (proc/process.h). La page 0 reste
//                       vide : un pointeur nul provoque une faute
//   0xFFFF800000000000  DIRECT_BASE : toute la mémoire physique, à la suite
//   0xFFFFFE0000000000  DEVICES_BASE : les registres des périphériques
//   0xFFFFFF0000000000  STACKS_BASE : les piles du noyau
//   0xFFFFFFFF80000000  KERNEL_BASE : le noyau
// La moitié haute est la même dans tous les espaces d'adressage.
#ifndef VMM_H
#define VMM_H

#include "bootinfo.h"

#define DIRECT_BASE 0xFFFF800000000000ull
#define DEVICES_BASE 0xFFFFFE0000000000ull
#define STACKS_BASE 0xFFFFFF0000000000ull
#define KERNEL_BASE 0xFFFFFFFF80000000ull

#define KERNEL_STACK_SIZE 65536ull

// Une table de pages ne contient que des adresses physiques, alors que le C ne
// manipule que des adresses virtuelles. On passe des unes aux autres par une
// simple addition. direct_offset vaut 0 tant qu'on utilise les tables du
// chargeur (adresse virtuelle = physique), puis DIRECT_BASE.
extern uint64_t direct_offset;

static inline void *phys_to_virt(uint64_t phys)
{
    return (void *)(phys + direct_offset);
}

// Seulement pour une adresse obtenue avec phys_to_virt
static inline uint64_t virt_to_phys(const void *virt)
{
    return (uint64_t)virt - direct_offset;
}

// Construit les tables du noyau et les met en service. Le bas de la mémoire
// reste accessible jusqu'à vmm_drop_identity, car on est encore sur la pile du
// chargeur, qui s'y trouve.
void vmm_init(const struct boot_info *bi);
void vmm_drop_identity(void);
// Sur chaque processeur, avant de se servir des tables du noyau
void vmm_init_cpu(void);

// Rend accessible une zone physique (table du firmware...) si elle ne l'est pas déjà, et renvoie son adresse virtuelle
void *vmm_map_physical(uint64_t phys, uint64_t size);

// Même chose pour les registres d'un périphérique, mais sans jamais passer par
// le cache du processeur : chaque lecture et chaque écriture doit l'atteindre.
// À demander une seule fois par périphérique. Ne pas utiliser virt_to_phys dessus.
volatile void *vmm_map_device(uint64_t phys, uint64_t size);

// Une nouvelle pile pour le noyau. Renvoie son sommet, ou 0 sans mémoire.
uint64_t vmm_new_stack(void);
void vmm_free_stack(uint64_t top);
int vmm_is_stack_guard(uint64_t virt);

// Les espaces d'adressage, désignés par l'adresse physique de leur PML4
enum { MAP_WRITE = 1, MAP_EXEC = 2, MAP_USER = 4, MAP_NO_CACHE = 8 };

uint64_t vmm_kernel_space(void);
uint64_t vmm_new_space(void);               // 0 s'il n'y a plus de mémoire
void vmm_switch(uint64_t space);
// Libère ses tables et toutes les pages de sa moitié basse
void vmm_free_space(uint64_t space);

// Associe la page virtuelle `virt` à la page physique `phys`. Renvoie 0 s'il
// n'y a plus de mémoire pour les tables.
int vmm_map(uint64_t space, uint64_t virt, uint64_t phys, int rights);
// Retire la page, et renvoie l'adresse physique qu'elle désignait. Au
// retour, tous les processeurs l'ont oubliée : on peut réutiliser la page.
uint64_t vmm_unmap(uint64_t space, uint64_t virt);

// Pour l'espace d'un programme, dont un seul thread se sert :
// la page physique derrière `virt` et ses droits (MAP_...), ou 0
uint64_t vmm_find(uint64_t space, uint64_t virt, int *rights);
// Les fonctions suivantes sont pour le thread qui est dans cet espace :
// Un nouvel espace avec les mêmes pages, en lecture seule dans les deux. 0 = plus de
// mémoire.
uint64_t vmm_share_space(uint64_t space);
// Change la page physique et les droits d'une page déjà présente
void vmm_set_page(uint64_t space, uint64_t virt, uint64_t phys, int rights);
// Change les droits des pages présentes de cette zone
void vmm_protect(uint64_t space, uint64_t start, uint64_t end, int rights);
// Rend les pages de cette zone, s'il y en a, et renvoie leur nombre
uint64_t vmm_clear(uint64_t space, uint64_t start, uint64_t end);

#endif
