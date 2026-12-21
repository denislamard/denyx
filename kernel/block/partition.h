// kernel/block/partition.h : le découpage d'un disque
#ifndef PARTITION_H
#define PARTITION_H

#include "block/block.h"

// Appelle `found` pour chaque partition. `number` commence à 1.
void partition_scan(struct block_device *disk,
                    void (*found)(struct block_device *disk, int number, uint64_t start,
                                  uint64_t count, const char *kind, const char *label));

#endif
