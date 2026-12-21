// kernel/lib/random.h : des nombres que personne ne peut deviner
#ifndef RANDOM_H
#define RANDOM_H

#include <stddef.h>
#include <stdint.h>

void random_init(void);
void random_fill(void *buffer, size_t size);

#endif
