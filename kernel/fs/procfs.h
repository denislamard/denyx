// kernel/fs/procfs.h : l'état du noyau, lisible comme des fichiers, dans /proc
#ifndef PROCFS_H
#define PROCFS_H

#include "fs/vfs.h"

struct node *procfs_init(void);

#endif
