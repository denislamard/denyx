// kernel/mm/heap.h : le tas du noyau
#ifndef HEAP_H
#define HEAP_H

#include <stddef.h>

// Comme malloc et free. L'adresse est un multiple de 16, et le contenu est
// quelconque. Renvoie 0 s'il n'y a plus de mémoire. kfree(0) ne fait rien.
// Pour des pages entières, pmm_alloc gaspille moins.
void *kmalloc(size_t size);
void kfree(void *address);

#endif
