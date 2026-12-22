// Pour compiler le code de musl dans denyx : fma.c ne prend de atomic.h de musl que
// a_clz_64, le nombre de bits à 0 en tête d'un nombre. Ce fichier n'est pas de musl.
#ifndef ATOMIC_H
#define ATOMIC_H

#include <stdint.h>

static inline int a_clz_64(uint64_t x)
{
	return __builtin_clzll(x);
}

#endif
