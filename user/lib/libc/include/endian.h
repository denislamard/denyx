// endian.h : l'ordre des octets d'un nombre en mémoire
//
// x86-64 range d'abord l'octet de poids faible (« little endian ») : 0x12345678 s'écrit
// 78 56 34 12. Le réseau veut l'inverse (« big endian ») : htobe32 retourne les octets.
#ifndef _ENDIAN_H
#define _ENDIAN_H

#include <stdint.h>

#define __LITTLE_ENDIAN 1234
#define __BIG_ENDIAN    4321
#define __PDP_ENDIAN    3412
#define __BYTE_ORDER    __LITTLE_ENDIAN

#define LITTLE_ENDIAN __LITTLE_ENDIAN
#define BIG_ENDIAN    __BIG_ENDIAN
#define PDP_ENDIAN    __PDP_ENDIAN
#define BYTE_ORDER    __BYTE_ORDER

// Retourner les octets. Des fonctions plutôt que __builtin_bswap16 : tcc ne le connaît pas.
static __inline uint16_t __bswap16(uint16_t x) { return (uint16_t)(x << 8 | x >> 8); }
static __inline uint32_t __bswap32(uint32_t x)
{
    return x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xff0000) | x << 24;
}
static __inline uint64_t __bswap64(uint64_t x)
{
    return (uint64_t)__bswap32((uint32_t)x) << 32 | __bswap32((uint32_t)(x >> 32));
}

#define htobe16(x) __bswap16(x)
#define be16toh(x) __bswap16(x)
#define htobe32(x) __bswap32(x)
#define be32toh(x) __bswap32(x)
#define htobe64(x) __bswap64(x)
#define be64toh(x) __bswap64(x)
#define htole16(x) (uint16_t)(x)
#define le16toh(x) (uint16_t)(x)
#define htole32(x) (uint32_t)(x)
#define le32toh(x) (uint32_t)(x)
#define htole64(x) (uint64_t)(x)
#define le64toh(x) (uint64_t)(x)

#endif
