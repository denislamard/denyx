// libc/src/multibyte.c : les caractères de plusieurs octets, dans la locale « C »
//
// Dans cette locale, un caractère est un octet, et wchar_t en garde simplement la valeur.
// Le texte UTF-8 (« é » = 2 octets) passe donc octet par octet, sans erreur.
#include "libc.h"

int mblen(const char *s, size_t n)
{
    return !s ? 0 : !n ? -1 : *s ? 1 : 0;       // s = 0 : « pas d'état à retenir »
}

int mbtowc(wchar_t *to, const char *s, size_t n)
{
    if (!s)
        return 0;
    if (!n)
        return -1;
    if (to)
        *to = (unsigned char)*s;
    return *s ? 1 : 0;
}

int wctomb(char *to, wchar_t c)
{
    if (!to)
        return 0;
    if ((unsigned)c > 255) {
        errno = EILSEQ;
        return -1;
    }
    *to = (char)c;
    return 1;
}

size_t mbstowcs(wchar_t *to, const char *from, size_t n)
{
    size_t i = 0;
    for (; from[i] && (!to || i < n); i++)
        if (to)
            to[i] = (unsigned char)from[i];
    if (to && i < n)
        to[i] = 0;
    return i;
}

size_t wcstombs(char *to, const wchar_t *from, size_t n)
{
    size_t i = 0;
    for (; from[i]; i++) {
        if ((unsigned)from[i] > 255) {
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (to) {
            if (i >= n)
                return i;
            to[i] = (char)from[i];
        }
    }
    if (to && i < n)
        to[i] = 0;
    return i;
}
