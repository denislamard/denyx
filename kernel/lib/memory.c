// kernel/lib/memory.c : copier et remplir de la mémoire
//
// gcc peut appeler ces fonctions de lui-même, par exemple pour copier une
// structure. « rep movsb » et « rep stosb » font la boucle dans le
// processeur : RDI = destination, RSI = source, RCX = nombre d'octets.
#include "lib/memory.h"

void *memcpy(void *dest, const void *src, size_t n)
{
    void *d = dest;
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
    return dest;
}

void *memset(void *dest, int byte, size_t n)
{
    void *d = dest;
    __asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(byte) : "memory");
    return dest;
}
