// kernel/lib/string.h : comparer et mesurer des textes
#ifndef STRING_H
#define STRING_H

#include <stddef.h>

size_t string_length(const char *s);
int string_equal(const char *a, const char *b);
int memory_equal(const void *a, const void *b, size_t n);

#endif
