// kernel/lib/string.c : comparer et mesurer des textes
#include "lib/string.h"

size_t string_length(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int string_equal(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int memory_equal(const void *a, const void *b, size_t n)
{
    const char *x = a, *y = b;
    while (n && *x == *y)
        x++, y++, n--;
    return n == 0;
}
