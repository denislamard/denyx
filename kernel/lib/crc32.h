// kernel/lib/crc32.h : une empreinte de 32 bits, pour repérer une donnée abîmée
#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

// Pour calculer en plusieurs fois : donner le résultat précédent, 0 au départ.
// Même calcul que zlib et que les partitions GPT.
uint32_t crc32(uint32_t previous, const void *data, size_t length);

#endif
