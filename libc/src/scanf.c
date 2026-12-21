// libc/src/scanf.c : sscanf, lire des valeurs dans un texte selon un format
//
//   int day, month;
//   if (sscanf("20/12", "%d/%d", &day, &month) == 2) ...
// Un espace dans le format saute tous les espaces du texte. Les autres caractères
// doivent y être tels quels.
#include "libc.h"
#include <ctype.h>

// Range un entier à l'adresse suivante, selon sa taille (hh h l ll)
static void store_integer(va_list *args, int size, unsigned long long v)
{
    if (size <= -2)
        *va_arg(*args, signed char *) = (signed char)v;
    else if (size == -1)
        *va_arg(*args, short *) = (short)v;
    else if (size == 0)
        *va_arg(*args, int *) = (int)v;
    else
        *va_arg(*args, long long *) = (long long)v;     // long et long long : 8 octets
}

int vsscanf(const char *text, const char *f, va_list given)
{
    const char *s = text;
    int count = 0;
    va_list args;
    va_copy(args, given);
    for (; *f; f++) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*s))
                s++;
            continue;
        }
        if (*f != '%' || f[1] == '%') {
            f += *f == '%';
            if (*s != *f)
                break;
            s++;
            continue;
        }
        int skip = 0, size = 0;
        size_t width = 0;
        if (*++f == '*') {
            skip = 1;
            f++;
        }
        for (; isdigit((unsigned char)*f); f++)
            width = width * 10 + (size_t)(*f - '0');
        for (;; f++)
            if (*f == 'h') size--;
            else if (*f == 'l' || *f == 'L' || *f == 'z' || *f == 'j' || *f == 't') size++;
            else break;
        char c = *f;
        if (c == 'n') {
            if (!skip)
                *va_arg(args, int *) = (int)(s - text);
            continue;
        }
        if (c != 'c' && c != '[')               // les autres sautent les espaces d'abord
            while (isspace((unsigned char)*s))
                s++;
        if (!*s) {
            va_end(args);
            return count ? count : EOF;
        }
        // Le morceau à lire, limité à `width`
        char piece[128];
        size_t limit = width && width < sizeof(piece) ? width : sizeof(piece) - 1;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'o' || c == 'p'
            || c == 'f' || c == 'e' || c == 'g' || c == 'E' || c == 'G') {
            size_t n = strnlen(s, limit);
            memcpy(piece, s, n);
            piece[n] = 0;
            char *end;
            if (c == 'f' || c == 'e' || c == 'g' || c == 'E' || c == 'G') {
                double v = strtod(piece, &end);
                if (end == piece)
                    break;
                if (!skip) {
                    if (size > 0)
                        *va_arg(args, double *) = v;
                    else
                        *va_arg(args, float *) = (float)v;
                }
            } else {
                int base = c == 'd' || c == 'u' ? 10 : c == 'i' ? 0 : c == 'o' ? 8 : 16;
                unsigned long long v = strtoull(piece, &end, base);
                if (end == piece)
                    break;
                if (!skip) {
                    if (c == 'p')
                        *va_arg(args, void **) = (void *)(uintptr_t)v;
                    else
                        store_integer(&args, size, v);
                }
            }
            s += end - piece;
        } else if (c == 's') {
            char *to = skip ? 0 : va_arg(args, char *);
            size_t n = 0;
            for (; s[n] && !isspace((unsigned char)s[n]) && (!width || n < width); n++)
                if (to)
                    to[n] = s[n];
            if (to)
                to[n] = 0;
            s += n;
        } else if (c == 'c') {
            char *to = skip ? 0 : va_arg(args, char *);
            size_t n = width ? width : 1;
            if (strnlen(s, n) < n)
                break;
            if (to)
                memcpy(to, s, n);
            s += n;
        } else if (c == '[') {                  // %[abc], %[^abc], %[a-z]
            const char *set = ++f;
            int negate = *set == '^';
            f += negate;
            if (*f == ']')
                f++;
            while (*f && *f != ']')
                f++;
            const char *set_end = f;
            set += negate;
            char *to = skip ? 0 : va_arg(args, char *);
            size_t n = 0;
            for (; s[n] && (!width || n < width); n++) {
                int found = 0;
                for (const char *p = set; p < set_end;)
                    if (p + 2 < set_end && p[1] == '-') {       // a-z
                        found |= s[n] >= p[0] && s[n] <= p[2];
                        p += 3;
                    } else
                        found |= s[n] == *p++;
                if (found == negate)
                    break;
                if (to)
                    to[n] = s[n];
            }
            if (!n)
                break;
            if (to)
                to[n] = 0;
            s += n;
            if (!*f)
                break;
        } else
            break;                              // inconnue
        if (!skip)
            count++;
    }
    va_end(args);
    return count;
}

int sscanf(const char *text, const char *f, ...)
{
    va_list args;
    va_start(args, f);
    int count = vsscanf(text, f, args);
    va_end(args);
    return count;
}
