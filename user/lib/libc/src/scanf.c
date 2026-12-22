// libc/src/scanf.c : sscanf et fscanf, lire des valeurs selon un format
//
//   int day, month;
//   if (sscanf("20/12", "%d/%d", &day, &month) == 2) ...
// Un espace dans le format saute tous les espaces du texte. Les autres caractères
// doivent y être tels quels.
//
// Le texte vient d'une chaîne (sscanf) ou d'un FILE (fscanf, scanf) : struct input
// cache la différence. Depuis un FILE, un nombre est d'abord recopié caractère par
// caractère tant qu'il peut en faire partie ; s'il en reste après le nombre (« 12- »),
// un seul revient dans le FILE, car ungetc n'en garde qu'un.
#include "libc.h"
#include <ctype.h>
#include <stdio.h>

struct input {
    const char *text;                   // sscanf : la chaîne
    FILE *file;                         // fscanf : le FILE
    size_t used;                        // combien de caractères ont été pris
};

// Le caractère suivant, sans le prendre, ou EOF
static int peek(struct input *in)
{
    if (in->text)
        return in->text[in->used] ? (unsigned char)in->text[in->used] : EOF;
    int c = getc(in->file);
    if (c != EOF)
        ungetc(c, in->file);
    return c;
}

static void take(struct input *in)
{
    if (!in->text)
        getc(in->file);
    in->used++;
}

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

// Peut-il faire partie d'un nombre lu par cette conversion ?
static int in_number(int c, char conversion)
{
    if (c == '+' || c == '-' || isdigit(c))
        return 1;
    if (conversion == 'd' || conversion == 'u' || conversion == 'o')
        return 0;
    if (isxdigit(c) || c == 'x' || c == 'X')
        return 1;
    // à virgule : « 1.5e3 », « 0x1p4 », « inf », « nan »
    return conversion != 'i' && conversion != 'x' && conversion != 'X' && conversion != 'p'
        && (c == '.' || strchr("pPiInNtTyY", c));
}

// Le nombre suivant, recopié dans piece. Rend sa longueur.
static size_t gather(struct input *in, char conversion, char *piece, size_t limit)
{
    size_t n = 0;
    if (in->text) {                     // la chaîne reste là : on la recopie telle quelle
        n = strnlen(in->text + in->used, limit);
        memcpy(piece, in->text + in->used, n);
    } else
        for (int c; n < limit && (c = peek(in)) != EOF && in_number(c, conversion); n++) {
            piece[n] = (char)c;
            getc(in->file);
        }
    piece[n] = 0;
    return n;
}

// Le nombre lu occupe `length` caractères des `gathered` recopiés
static void consume(struct input *in, const char *piece, size_t length, size_t gathered)
{
    if (in->text)
        in->used += length;
    else {
        in->used += length;
        if (length < gathered)          // le premier caractère de trop revient
            ungetc((unsigned char)piece[length], in->file);
    }
}

static int scan(struct input *in, const char *f, va_list given)
{
    int count = 0, any = 0;             // any : au moins une conversion a été tentée
    va_list args;
    va_copy(args, given);
    for (; *f; f++) {
        if (isspace((unsigned char)*f)) {
            while (peek(in) != EOF && isspace(peek(in)))
                take(in);
            continue;
        }
        if (*f != '%' || f[1] == '%') {
            f += *f == '%';
            if (peek(in) != (unsigned char)*f)
                break;
            take(in);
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
                *va_arg(args, int *) = (int)in->used;
            continue;
        }
        if (c != 'c' && c != '[')               // les autres sautent les espaces d'abord
            while (peek(in) != EOF && isspace(peek(in)))
                take(in);
        if (peek(in) == EOF) {
            va_end(args);
            return count || any ? count : EOF;
        }
        any = 1;
        // Le morceau à lire, limité à `width`
        char piece[128];
        size_t limit = width && width < sizeof(piece) ? width : sizeof(piece) - 1;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'o' || c == 'p'
            || c == 'f' || c == 'e' || c == 'g' || c == 'E' || c == 'G' || c == 'a'
            || c == 'A' || c == 'F') {
            size_t n = gather(in, c, piece, limit);
            char *end;
            if (strchr("feEgGaAF", c)) {
                long double v = strtold(piece, &end);
                if (end == piece)
                    break;
                if (!skip) {
                    if (size > 1)
                        *va_arg(args, long double *) = v;
                    else if (size > 0)
                        *va_arg(args, double *) = (double)v;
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
            consume(in, piece, (size_t)(end - piece), n);
        } else if (c == 's') {
            char *to = skip ? 0 : va_arg(args, char *);
            size_t n = 0;
            for (int k; (k = peek(in)) != EOF && !isspace(k) && (!width || n < width); n++) {
                if (to)
                    to[n] = (char)k;
                take(in);
            }
            if (to)
                to[n] = 0;
        } else if (c == 'c') {
            char *to = skip ? 0 : va_arg(args, char *);
            size_t n = width ? width : 1, i = 0;
            for (int k; i < n && (k = peek(in)) != EOF; i++) {
                if (to)
                    to[i] = (char)k;
                take(in);
            }
            if (i < n)
                break;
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
            for (int k; (k = peek(in)) != EOF && (!width || n < width); n++) {
                int found = 0;
                for (const char *p = set; p < set_end;)
                    if (p + 2 < set_end && p[1] == '-') {       // a-z
                        found |= k >= (unsigned char)p[0] && k <= (unsigned char)p[2];
                        p += 3;
                    } else
                        found |= k == (unsigned char)*p++;
                if (found == negate)
                    break;
                if (to)
                    to[n] = (char)k;
                take(in);
            }
            if (!n)
                break;
            if (to)
                to[n] = 0;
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

int vsscanf(const char *text, const char *f, va_list args)
{
    struct input in = { .text = text };
    return scan(&in, f, args);
}

int vfscanf(FILE *file, const char *f, va_list args)
{
    struct input in = { .file = file };
    return scan(&in, f, args);
}

int vscanf(const char *f, va_list args) { return vfscanf(stdin, f, args); }

int sscanf(const char *text, const char *f, ...)
{
    va_list args;
    va_start(args, f);
    int count = vsscanf(text, f, args);
    va_end(args);
    return count;
}

int fscanf(FILE *file, const char *f, ...)
{
    va_list args;
    va_start(args, f);
    int count = vfscanf(file, f, args);
    va_end(args);
    return count;
}

int scanf(const char *f, ...)
{
    va_list args;
    va_start(args, f);
    int count = vfscanf(stdin, f, args);
    va_end(args);
    return count;
}
