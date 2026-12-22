// kernel/block/block.h : les disques, quel que soit leur pilote
//
// Un disque se lit par blocs entiers, de 512 octets le plus souvent. Un
// « périphérique bloc » est un disque, ou une partition d'un disque. Chacun
// apparaît dans /dev, où on peut le lire comme un fichier ordinaire.
//
// On n'écrit que dans une partition nommée DENYX-ROOT, celle que make image
// fabrique pour denyx. Toutes les autres, et les disques entiers, sont en lecture
// seule, quoi que fassent les étages du dessus : `write` vaut alors 0.
#ifndef BLOCK_H
#define BLOCK_H

#include "fs/vfs.h"

#define ROOT_LABEL "DENYX-ROOT"

struct block_device {
    struct node node;               // dans /dev ; doit rester en premier
    char name[16];                  // « usb0 », « usb0p1 »
    char label[40];                 // modèle du disque, ou nom de la partition
    const char *kind;               // type de partition, 0 pour un disque
    uint32_t block_size;
    uint64_t block_count;

    // Lit des blocs qui se suivent. Renvoie 0 ou une erreur.
    int (*read)(struct block_device *b, uint64_t first, uint32_t count, void *buffer);
    int (*write)(struct block_device *b, uint64_t first, uint32_t count, const void *buffer);
    int (*flush)(struct block_device *b);       // attend que tout soit bien écrit
    void (*release)(struct block_device *b);    // plus personne ne s'en sert
    void *data;                     // au pilote

    // Comment écrire sur ce disque, pour ses partitions DENYX-ROOT
    int (*disk_write)(struct block_device *b, uint64_t first, uint32_t count,
                      const void *buffer);
    int (*disk_flush)(struct block_device *b);

    struct block_device *disk;      // une partition : son disque...
    uint64_t start;                 // ... et son premier bloc
    struct block_device *next;      // dans la liste de tous
};

// Un disque vide, à remplir puis à donner à block_add. 0 = plus de mémoire.
struct block_device *block_new(void);

// Pour un pilote de disque : comment écrire. Seules les partitions DENYX-ROOT
// s'en serviront. À appeler avant block_add.
void block_set_write(struct block_device *disk,
                     int (*write)(struct block_device *, uint64_t, uint32_t, const void *),
                     int (*flush)(struct block_device *));

// Donne au disque un nom qui commence par `prefix`, cherche ses partitions, et
// met le tout dans /dev
int block_add(struct block_device *disk, const char *prefix);
// Le disque est parti. Sa mémoire est rendue quand plus personne ne s'en sert.
void block_remove(struct block_device *disk);

// Lit des octets à n'importe quelle position. Renvoie leur nombre, moins que
// demandé à la fin, ou une erreur.
int64_t block_read_bytes(struct block_device *b, void *buffer, uint64_t offset, uint64_t count);

// Écrit des octets, dans une partition où c'est permis. Renvoie 0 ou une erreur.
int block_write_bytes(struct block_device *b, const void *buffer, uint64_t offset,
                      uint64_t count);
int block_flush(struct block_device *b);

// La première partition qui porte ce nom, à rendre avec node_put, ou 0
struct block_device *block_find_label(const char *label);

struct block_device *block_from_node(struct node *n);      // 0 si ce n'est pas un disque

void block_print(void);             // la liste des disques et des partitions

#endif
