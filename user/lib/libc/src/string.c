// libc/src/string.c : la mémoire et les textes
#include "libc.h"
#include <ctype.h>
#include <fnmatch.h>
#include <strings.h>

// Sans cela, gcc pourrait reconnaître une copie dans la boucle de memcpy et la
// remplacer par... un appel à memcpy
#pragma GCC optimize ("no-tree-loop-distribute-patterns")

void *memcpy(void *to, const void *from, size_t n)
{
    void *t = to;
    __asm__ volatile ("rep movsb" : "+D"(t), "+S"(from), "+c"(n) : : "memory");
    return to;
}

void *memmove(void *to, const void *from, size_t n)     // les zones se recouvrent
{
    char *t = to;
    const char *f = from;
    if (t <= f || t >= f + n)
        return memcpy(to, from, n);
    while (n-- > 0)
        t[n] = f[n];
    return to;
}

void *memset(void *to, int byte, size_t n)
{
    void *t = to;
    __asm__ volatile ("rep stosb" : "+D"(t), "+c"(n) : "a"(byte) : "memory");
    return to;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] - y[i];
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (uint8_t)*a - (uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n > 0; n--, a++, b++)
        if (*a != *b || !*a)
            return (uint8_t)*a - (uint8_t)*b;
    return 0;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)s;
        if (!*s)
            return 0;
    }
}

void *memchr(const void *s, int byte, size_t n)
{
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++)
        if (p[i] == (unsigned char)byte)
            return (void *)(p + i);
    return 0;
}

size_t strnlen(const char *s, size_t most)
{
    size_t n = 0;
    while (n < most && s[n])
        n++;
    return n;
}

char *strrchr(const char *s, int c)
{
    const char *last = 0;
    for (;; s++) {
        if (*s == (char)c)
            last = s;
        if (!*s)
            return (char *)last;
    }
}

char *strcpy(char *to, const char *from)
{
    return memcpy(to, from, strlen(from) + 1);
}

char *stpcpy(char *to, const char *from)
{
    size_t n = strlen(from);
    memcpy(to, from, n + 1);
    return to + n;
}

char *stpncpy(char *to, const char *from, size_t n)
{
    size_t length = strnlen(from, n);
    memcpy(to, from, length);
    memset(to + length, 0, n - length);
    return to + length;
}

char *strncpy(char *to, const char *from, size_t n)
{
    size_t length = strnlen(from, n);
    memcpy(to, from, length);
    memset(to + length, 0, n - length);
    return to;
}

char *strcat(char *to, const char *from)
{
    strcpy(to + strlen(to), from);
    return to;
}

char *strncat(char *to, const char *from, size_t n)
{
    size_t at = strlen(to), length = strnlen(from, n);
    memcpy(to + at, from, length);
    to[at + length] = 0;
    return to;
}

char *strstr(const char *s, const char *wanted)
{
    size_t n = strlen(wanted);
    for (; *s; s++)
        if (strncmp(s, wanted, n) == 0)
            return (char *)s;
    return n ? 0 : (char *)s;
}

size_t strspn(const char *s, const char *accepted)
{
    size_t n = 0;
    while (s[n] && strchr(accepted, s[n]))
        n++;
    return n;
}

size_t strcspn(const char *s, const char *rejected)
{
    size_t n = 0;
    while (s[n] && !strchr(rejected, s[n]))
        n++;
    return n;
}

char *strpbrk(const char *s, const char *wanted)
{
    s += strcspn(s, wanted);
    return *s ? (char *)s : 0;
}

char *strtok_r(char *s, const char *separators, char **rest)
{
    s = s ? s : *rest;
    s += strspn(s, separators);
    if (!*s) {
        *rest = s;
        return 0;
    }
    char *end = s + strcspn(s, separators);
    if (*end)
        *end++ = 0;
    *rest = end;
    return s;
}

char *strtok(char *s, const char *separators)
{
    static char *rest = "";
    return strtok_r(s, separators, &rest);
}

char *strndup(const char *s, size_t most)
{
    size_t n = strnlen(s, most);
    char *copy = malloc(n + 1);
    if (copy) {
        memcpy(copy, s, n);
        copy[n] = 0;
    }
    return copy;
}

char *strdup(const char *s) { return strndup(s, strlen(s)); }

int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
        a++, b++;
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n > 0; n--, a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b) || !*a)
            return tolower((unsigned char)*a) - tolower((unsigned char)*b);
    return 0;
}

int parse_number(const char *s, long *value)
{
    int negative = *s == '-';
    long v = 0;
    s += negative;
    if (!*s)
        return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9' || __builtin_mul_overflow(v, 10, &v)
            || __builtin_add_overflow(v, *s - '0', &v))
            return 0;
    *value = negative ? -v : v;
    return 1;
}

const char *base_name(const char *path)
{
    const char *name = path;
    for (; *path; path++)
        if (*path == '/' && path[1])
            name = path + 1;
    return name;
}

// Le caractère suivant du nom est-il dans [abc], [a-z] ou [!0-9] ? p pointe après « [ ».
// Renvoie la fin de la liste (après « ] »), ou 0 si elle n'est pas fermée.
static const char *in_brackets(const char *p, uint32_t c, int *found)
{
    int negate = *p == '!' || *p == '^';
    p += negate;
    *found = 0;
    for (int first = 1; *p && (*p != ']' || first); first = 0) {
        uint32_t low = next_character(&p), high = low;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++;
            high = next_character(&p);
        }
        if (c >= low && c <= high)
            *found = 1;
    }
    if (*p != ']')
        return 0;
    *found ^= negate;
    return p + 1;
}

int fnmatch(const char *p, const char *name, int flags)
{
    const char *start = name;
    for (; *p; p++) {
        if (*name == '.' && flags & FNM_PERIOD && name == start && *p != '.')
            return FNM_NOMATCH;
        if (*p == '*') {
            while (p[1] == '*')
                p++;
            for (;; name++) {
                if (fnmatch(p + 1, name, flags & ~FNM_PERIOD) == 0)
                    return 0;
                if (!*name || (*name == '/' && flags & FNM_PATHNAME))
                    return FNM_NOMATCH;
            }
        }
        if (!*name)
            return FNM_NOMATCH;
        if (*p == '?') {                // un caractère entier, en UTF-8
            if (*name == '/' && flags & FNM_PATHNAME)
                return FNM_NOMATCH;
            next_character(&name);
            continue;
        }
        if (*p == '[') {
            const char *after = name;
            int found;
            const char *end = in_brackets(p + 1, next_character(&after), &found);
            if (end) {
                if (!found)
                    return FNM_NOMATCH;
                name = after;
                p = end - 1;
                continue;
            }
        }
        if (*p == '\\' && p[1] && !(flags & FNM_NOESCAPE))
            p++;
        if (*p != *name++)
            return FNM_NOMATCH;
    }
    return *name ? FNM_NOMATCH : 0;
}

void size_text(char *text, size_t size, uint64_t bytes)
{
    static const char units[] = "KMGT";
    int unit = -1;
    uint64_t tenths = bytes * 10;
    if (bytes < 1024) {
        snprintf(text, size, "%lu B", (unsigned long)bytes);
        return;
    }
    while (unit < 0 || (tenths >= 10240 && unit < 3)) {
        tenths = (tenths + 512) / 1024;
        unit++;
    }
    snprintf(text, size, "%lu.%lu %cB", (unsigned long)(tenths / 10), (unsigned long)(tenths % 10),
             units[unit]);
}

uint32_t next_character(const char **s)
{
    const uint8_t *b = (const uint8_t *)*s;
    int more = b[0] >= 0xF0 ? 3 : b[0] >= 0xE0 ? 2 : b[0] >= 0xC0 ? 1 : 0;
    uint32_t c = more ? b[0] & (0x3F >> more) : b[0];
    for (int i = 1; i <= more; i++) {
        if ((b[i] & 0xC0) != 0x80) {        // ce n'était pas de l'UTF-8
            *s += 1;
            return b[0];
        }
        c = c << 6 | (b[i] & 0x3F);
    }
    *s += more + 1;
    return c;
}

size_t put_character(uint32_t c, char bytes[4])
{
    if (c < 0x80) {
        bytes[0] = (char)c;
        return 1;
    }
    size_t n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (size_t i = n - 1; i > 0; i--, c >>= 6)
        bytes[i] = (char)(0x80 | (c & 0x3F));
    bytes[0] = (char)((0xF00u >> n) | c);
    return n;
}

// Tri fusion : on trie des paires, puis on réunit des groupes deux fois plus grands
int sort(const char **list, size_t count, int (*compare)(const char *, const char *))
{
    const char **other = malloc((count + 1) * sizeof(*other)), **from = list, **to = other;
    if (!other)
        return 0;
    for (size_t step = 1; step < count; step *= 2) {
        for (size_t start = 0; start < count; start += 2 * step) {
            size_t a = start, middle = start + step < count ? start + step : count;
            size_t b = middle, end = middle + step < count ? middle + step : count;
            for (size_t i = start; i < end; i++)
                to[i] = a < middle && (b == end || compare(from[a], from[b]) <= 0)
                      ? from[a++] : from[b++];
        }
        const char **t = from;
        from = to;
        to = t;
    }
    if (from != list)
        memcpy(list, from, count * sizeof(*list));
    free(other);
    return 1;
}
