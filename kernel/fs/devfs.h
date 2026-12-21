// kernel/fs/devfs.h : les périphériques vus comme des fichiers, dans /dev
#ifndef DEVFS_H
#define DEVFS_H

#include "fs/vfs.h"

int devfs_is_console(const struct node *n);
int devfs_descriptor(const struct node *n);     // 0 pour /dev/stdin... ; -1 pour les autres
struct node *devfs_init(void);      // avec la console, null...

// Ajoute ou retire un périphérique. Le nœud appartient à celui qui l'ajoute ;
// devfs en garde une référence tant qu'il y est.
int devfs_add(const char *name, struct node *device);
void devfs_remove(const char *name);

#endif
