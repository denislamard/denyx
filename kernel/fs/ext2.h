// kernel/fs/ext2.h : le système de fichiers ext2, sur un disque
#ifndef EXT2_H
#define EXT2_H

#include "block/block.h"

// Lit le système de fichiers de cette partition, et renvoie sa racine dans
// `root`. Affiche ce qu'il trouve. Il n'est modifiable que si la partition
// l'est (voir block.h) et s'il a été arrêté proprement.
int ext2_open(struct block_device *device, struct node **root);

// Envoie sur le disque tout ce qui ne l'est pas encore. C'est fait tout seul
// deux fois par seconde.
int ext2_sync_all(void);
// Pareil, juste avant d'éteindre : qui veut lire ou écrire ensuite attend toujours
void ext2_stop_all(void);

#endif
