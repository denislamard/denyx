// kernel/lib/memory.h : copier et remplir de la mémoire
#ifndef MEMORY_H
#define MEMORY_H

#include <stddef.h>

void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *dest, int byte, size_t n);

#endif
