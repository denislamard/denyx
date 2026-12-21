// kernel/fs/tmpfs.h : des fichiers en mémoire, perdus à l'extinction
#ifndef TMPFS_H
#define TMPFS_H

#include "fs/vfs.h"

struct node *tmpfs_new(uint32_t mode);       // un système de fichiers vide : sa racine

#endif
