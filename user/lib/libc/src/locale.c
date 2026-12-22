// libc/src/locale.c : la seule locale de denyx, « C » (voir include/locale.h)
#include "libc.h"
#include <limits.h>
#include <locale.h>

char *setlocale(int category, const char *name)
{
    if (category < 0 || category > LC_ALL)
        return 0;
    if (!name || !*name || !strcmp(name, "C") || !strcmp(name, "POSIX"))
        return "C";
    return 0;
}

struct lconv *localeconv(void)
{
    // CHAR_MAX : « rien n'est prévu » pour ce réglage
    static struct lconv c = {
        ".", "", "", "", "", "", "", "", "", "",
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
        CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
    };
    return &c;
}

// Dans la locale « C », l'ordre alphabétique est celui des octets
int strcoll(const char *a, const char *b) { return strcmp(a, b); }

// La forme à comparer avec strcmp : ici, le texte lui-même
size_t strxfrm(char *to, const char *from, size_t size)
{
    size_t length = strlen(from);
    if (length < size)
        memcpy(to, from, length + 1);
    return length;
}
