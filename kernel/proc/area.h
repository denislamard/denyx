// kernel/proc/area.h : l'espace d'adressage d'un programme, zone par zone
//
// Les tables de pages disent où est chaque page présente. Les zones disent ce que le
// programme a le DROIT de toucher : son code, son tas, sa pile, et ce qu'il a demandé
// avec mmap. Une page n'est donnée qu'au premier accès : le processeur signale une
// faute, memory_touch regarde la zone, et fournit ce qu'il faut.
//
// Deux programmes peuvent avoir la même page :
//   copie privée   fork ne recopie rien. Les deux gardent les mêmes pages, en lecture
//                  seule. Le premier qui écrit fait une faute, et reçoit alors sa
//                  copie : c'est le « copy-on-write ».
//   partagée       demandée avec MAP_SHARED : ce que l'un écrit, l'autre le voit.
#ifndef AREA_H
#define AREA_H

#include "fs/vfs.h"

struct shared;                          // les pages communes (area.c)

struct area {
    struct area *next;                  // par adresse croissante, sans se toucher
    uint64_t start, end;
    int rights;                         // MEMORY_...
    int fixed;                          // le tas ou la pile : mmap n'y touche pas
    int read_only_file;                 // partagée, mais le fichier n'est pas à écrire
    struct shared *shared;              // 0 = copie privée
    struct node *node;                  // d'où vient le contenu, 0 = des zéros
    uint64_t offset;                    // où commence la zone dans le fichier
    char name[24];                      // pour /proc/<pid>/maps
};

struct address_space {
    uint64_t tables;                    // adresse physique de la PML4
    struct area *areas;
    uint64_t pages;                     // pages présentes
    uint64_t heap_start, heap_end;
};

int memory_new(struct address_space *m);
int memory_copy(struct address_space *from, struct address_space *to);      // fork
// Rend tout. Cet espace ne doit plus être en service.
void memory_free(struct address_space *m);

// Ajoute une zone, sans ses pages
int memory_add(struct address_space *m, uint64_t start, uint64_t end, int rights,
               const char *name);
// Le tas commence ici. Il grandit ensuite avec memory_set_heap_end.
int memory_start_heap(struct address_space *m, uint64_t start);
uint64_t memory_set_heap_end(struct address_space *m, uint64_t end);

// Rend cet accès possible s'il est permis (MEMORY_READ, WRITE ou EXECUTE), sinon
// renvoie une erreur. Peut lire un fichier, donc dormir.
int memory_touch(struct address_space *m, uint64_t address, int access);
// Sans rien changer : la zone le permet-elle ?
int memory_allows(const struct address_space *m, uint64_t address, int access);

// La page est-elle là, avec ce droit ?
int memory_is_ready(const struct address_space *m, uint64_t address, int access);

// Pour charger un programme, dans un espace pas encore en service : donne tout de suite
// cette page, vide, quels que soient les droits de sa zone
int memory_load_page(struct address_space *m, uint64_t page, uint64_t *phys);

// Les appels système du même nom, pour l'espace en service. `node` est le fichier
// ouvert avec `flags`, ou 0. memory_map renvoie l'adresse.
int64_t memory_map(struct address_space *m, uint64_t address, uint64_t size, int rights,
                   int kind, struct node *node, int flags, uint64_t offset);
int memory_unmap(struct address_space *m, uint64_t address, uint64_t size);
int memory_protect(struct address_space *m, uint64_t address, uint64_t size, int rights);
int memory_sync(struct address_space *m, uint64_t address, uint64_t size);

int memory_list(const struct address_space *m, char *text, int size);

#endif
