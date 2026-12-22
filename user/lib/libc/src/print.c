// libc/src/print.c : printf et ses cousins
//
// Une seule fonction lit le format : format(). Elle donne le texte par morceaux à une
// « sortie » : un tableau (snprintf), un FILE (fprintf) ou un fichier ouvert (dprintf).
// Pour ces deux derniers, on passe par un petit tampon local : un printf vers stderr
// part ainsi en un seul write, au lieu d'un par morceau.
#include "libc.h"
#include <math.h>
#include "float_format.h"

struct output {
    void (*put)(struct output *o, const char *s, size_t n);
    size_t count;                       // tout ce qui a été produit
    // Pour un tableau
    char *text;
    size_t size;
    // Pour un FILE ou un fichier ouvert : le tampon local
    FILE *file;
    int fd;
    char chunk[512];
    size_t filled;
};

static void emit(struct output *o, const char *s, size_t n)
{
    o->count += n;
    o->put(o, s, n);
}

static void emit_repeated(struct output *o, char c, size_t n)
{
    char block[32];
    memset(block, c, sizeof(block));
    while (n) {
        size_t k = n < sizeof(block) ? n : sizeof(block);
        emit(o, block, k);
        n -= k;
    }
}

// ── Ce qu'on sait d'une conversion : %-08.3lx ──
struct spec {
    int left, plus, space, alternate, zero;     // - + espace # 0
    size_t width;
    int precision;                              // -1 : pas donnée
    char conversion;
};

// Écrit `body` (avec son signe ou son préfixe à part) dans sa largeur
static void emit_field(struct output *o, const struct spec *s, const char *prefix,
                       const char *body, size_t length, size_t zeros)
{
    size_t total = strlen(prefix) + zeros + length;
    size_t blank = s->width > total ? s->width - total : 0;
    if (s->zero && !s->left && s->precision < 0 && s->conversion != 's' && s->conversion != 'c') {
        zeros += blank;                         // -0042 : les zéros après le signe
        blank = 0;
    }
    if (!s->left)
        emit_repeated(o, ' ', blank);
    emit(o, prefix, strlen(prefix));
    emit_repeated(o, '0', zeros);
    emit(o, body, length);
    if (s->left)
        emit_repeated(o, ' ', blank);
}

static void emit_integer(struct output *o, const struct spec *s, unsigned long long v,
                         int negative)
{
    char digits[32], prefix[3] = "";
    int nonzero = v != 0;
    unsigned base = s->conversion == 'o' ? 8 : s->conversion == 'x' || s->conversion == 'X'
                  || s->conversion == 'p' ? 16 : 10;
    const char *symbols = s->conversion == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t at = sizeof(digits);
    if (v || s->precision != 0)                 // %.0d de 0 n'écrit rien
        do
            digits[--at] = symbols[v % base];
        while (v /= base);
    size_t length = sizeof(digits) - at;
    if (negative)
        prefix[0] = '-';
    else if (s->plus)
        prefix[0] = '+';
    else if (s->space)
        prefix[0] = ' ';
    if ((s->alternate && base == 16 && nonzero) || s->conversion == 'p')
        memcpy(prefix, s->conversion == 'X' ? "0X" : "0x", 3);
    size_t zeros = s->precision > 0 && (size_t)s->precision > length
                 ? (size_t)s->precision - length : 0;
    if (s->alternate && base == 8 && !zeros && (!length || digits[at] != '0'))
        zeros = 1;
    emit_field(o, s, prefix, digits + at, length, zeros);
}

// ── Les nombres à virgule ──
// %a : le nombre en base 16, exactement comme il est rangé. 1.5 s'écrit 0x1.8p+0 :
// le chiffre 1, puis les 52 bits suivants en 13 chiffres hexadécimaux, et l'exposant de 2.
// Sans précision, les zéros de la fin sont retirés.
static size_t hex_digits(double v, int precision, char upper, char *out, size_t room)
{
    union { double value; uint64_t bits; } u = { .value = v };
    const char *symbols = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    uint64_t fraction = u.bits & ((1ull << 52) - 1);
    int exponent = (int)(u.bits >> 52 & 0x7FF), lead = 1;
    if (exponent == 0) {                        // zéro, ou trop petit pour avoir le 1
        lead = 0;
        exponent = fraction ? -1022 : 0;
    } else
        exponent -= 1023;
    if (precision >= 0 && precision < 13) {     // arrondir au chiffre demandé
        int dropped = (13 - precision) * 4;
        uint64_t half = 1ull << (dropped - 1), rest = fraction & ((1ull << dropped) - 1);
        fraction >>= dropped;
        if (rest > half || (rest == half && (fraction & 1)))
            fraction++;
        if (fraction >> (precision * 4)) {      // 0x1.f arrondi à 0x2
            fraction = 0;
            lead++;
        }
        fraction <<= dropped;
    }
    size_t n = 0;
    out[n++] = '0';
    out[n++] = upper ? 'X' : 'x';
    out[n++] = (char)('0' + lead);
    int count = precision >= 0 ? precision : 13;
    if (precision < 0)
        while (count > 0 && !(fraction >> ((13 - count) * 4) & 0xF))
            count--;
    if (count > 0)
        out[n++] = '.';
    for (int i = 0; i < count && n + 8 < room; i++)
        out[n++] = i < 13 ? symbols[fraction >> ((12 - i) * 4) & 0xF] : '0';
    n += (size_t)snprintf(out + n, room - n, "%c%+d", upper ? 'P' : 'p', exponent);
    return n;
}

static void put_float(void *o, const char *text, size_t length)
{
    emit(o, text, length);
}

// %e %f %g : float_format, repris de musl, écrit les chiffres exacts du nombre.
// %a : hex_digits, qui écrit les petits nombres comme glibc (0x0.0000000000001p-1022).
static void emit_double(struct output *o, struct spec *s, long double v)
{
    if (s->conversion == 'a' || s->conversion == 'A') {
        char out[64], prefix[2] = "";
        int negative = signbit(v);
        double d = negative ? -(double)v : (double)v;
        if (negative)
            prefix[0] = '-';
        else if (s->plus)
            prefix[0] = '+';
        else if (s->space)
            prefix[0] = ' ';
        int upper = s->conversion == 'A';
        if (d != d || d > 1.7976931348623157e308) {     // NaN, ou l'infini
            s->zero = 0;
            emit_field(o, s, prefix, d != d ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf"),
                       3, 0);
            return;
        }
        emit_field(o, s, prefix, out, hex_digits(d, s->precision, (char)upper, out, sizeof(out)), 0);
        return;
    }
    struct float_output f = { put_float, o };
    int flags = (s->left ? LEFT_ADJ : 0) | (s->plus ? MARK_POS : 0) | (s->space ? PAD_POS : 0)
              | (s->alternate ? ALT_FORM : 0) | (s->zero ? ZERO_PAD : 0);
    float_format(&f, v, (int)s->width, s->precision, (int)flags, s->conversion);
}

// ── Le format ──
static void format(struct output *o, const char *f, va_list args)
{
    for (; *f; f++) {
        if (*f != '%') {
            const char *end = strchr(f, '%');
            size_t n = end ? (size_t)(end - f) : strlen(f);
            emit(o, f, n);
            f += n - 1;
            continue;
        }
        struct spec s = { .precision = -1 };
        for (f++;; f++)
            if (*f == '-') s.left = 1;
            else if (*f == '+') s.plus = 1;
            else if (*f == ' ') s.space = 1;
            else if (*f == '#') s.alternate = 1;
            else if (*f == '0') s.zero = 1;
            else break;
        if (*f == '*') {
            int w = va_arg(args, int);
            s.left |= w < 0;
            s.width = (size_t)(w < 0 ? -w : w);
            f++;
        } else
            for (; *f >= '0' && *f <= '9'; f++)
                s.width = s.width * 10 + (size_t)(*f - '0');
        if (*f == '.') {
            s.precision = 0;
            if (*++f == '*') {
                s.precision = va_arg(args, int);
                f++;
            } else
                for (; *f >= '0' && *f <= '9'; f++)
                    s.precision = s.precision * 10 + (*f - '0');
        }
        // La taille de l'entier : hh h l ll z j t (L pour un long double : ignoré)
        int size = 0, long_double = 0;          // -2 hh, -1 h, 1 l, 2 ll
        for (;; f++)
            if (*f == 'h') size--;
            else if (*f == 'l') size++;
            else if (*f == 'z' || *f == 'j' || *f == 't') size = 2;
            else if (*f == 'L') long_double = 1;
            else break;
        s.conversion = *f;
        switch (*f) {
        case 'd': case 'i': {
            long long v = size >= 1 ? (size == 1 ? va_arg(args, long) : va_arg(args, long long))
                        : va_arg(args, int);
            v = size == -1 ? (short)v : size == -2 ? (signed char)v : v;
            emit_integer(o, &s, v < 0 ? -(unsigned long long)v : (unsigned long long)v, v < 0);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            unsigned long long v = size >= 1 ? (size == 1 ? va_arg(args, unsigned long)
                                                          : va_arg(args, unsigned long long))
                                 : va_arg(args, unsigned);
            v = size == -1 ? (unsigned short)v : size == -2 ? (unsigned char)v : v;
            emit_integer(o, &s, v, 0);
            break;
        }
        case 'p':
            emit_integer(o, &s, (uintptr_t)va_arg(args, void *), 0);
            break;
        case 'c': {
            char c = (char)va_arg(args, int);
            emit_field(o, &s, "", &c, 1, 0);
            break;
        }
        case 's': {
            const char *t = va_arg(args, const char *);
            t = t ? t : "(null)";
            size_t n = s.precision >= 0 ? strnlen(t, (size_t)s.precision) : strlen(t);
            emit_field(o, &s, "", t, n, 0);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            emit_double(o, &s, long_double ? va_arg(args, long double)
                                           : va_arg(args, double));
            break;
        case 'n':
            *va_arg(args, int *) = (int)o->count;
            break;
        case 0:
            return;
        default:                                // %% et les inconnues
            emit(o, f, 1);
        }
    }
}

// ── Les sorties ──
static void put_text(struct output *o, const char *s, size_t n)
{
    size_t at = o->count - n;                   // emit a déjà compté
    for (size_t i = 0; i < n && at + i + 1 < o->size; i++)
        o->text[at + i] = s[i];
}

static void send_chunk(struct output *o)
{
    if (o->file)
        fwrite(o->chunk, 1, o->filled, o->file);
    else
        write_all(o->fd, o->chunk, o->filled);
    o->filled = 0;
}

static void put_chunk(struct output *o, const char *s, size_t n)
{
    while (n) {
        if (o->filled == sizeof(o->chunk))
            send_chunk(o);
        size_t k = sizeof(o->chunk) - o->filled < n ? sizeof(o->chunk) - o->filled : n;
        memcpy(o->chunk + o->filled, s, k);
        o->filled += k;
        s += k;
        n -= k;
    }
}

int vsnprintf(char *text, size_t size, const char *f, va_list args)
{
    struct output o = { .put = put_text, .text = text, .size = size };
    format(&o, f, args);
    if (size)
        text[o.count < size ? o.count : size - 1] = 0;
    return (int)o.count;
}

int vfprintf(FILE *file, const char *f, va_list args)
{
    struct output o = { .put = put_chunk, .file = file };
    format(&o, f, args);
    send_chunk(&o);
    return ferror(file) ? -1 : (int)o.count;
}

int vdprintf(int fd, const char *f, va_list args)
{
    struct output o = { .put = put_chunk, .fd = fd };
    format(&o, f, args);
    send_chunk(&o);
    return (int)o.count;
}

int vprintf(const char *f, va_list args) { return vfprintf(stdout, f, args); }
int vsprintf(char *text, const char *f, va_list args) { return vsnprintf(text, (size_t)-1 / 2, f, args); }

int vasprintf(char **text, const char *f, va_list args)
{
    va_list again;
    va_copy(again, args);
    int n = vsnprintf(0, 0, f, args);
    *text = malloc((size_t)n + 1);
    if (*text)
        vsnprintf(*text, (size_t)n + 1, f, again);
    va_end(again);
    return *text ? n : -1;
}

#define WITH_ARGUMENTS(last, call)          \
    va_list args;                           \
    va_start(args, last);                   \
    int result = call;                      \
    va_end(args);                           \
    return result;

int printf(const char *f, ...) { WITH_ARGUMENTS(f, vfprintf(stdout, f, args)) }
int fprintf(FILE *file, const char *f, ...) { WITH_ARGUMENTS(f, vfprintf(file, f, args)) }
int dprintf(int fd, const char *f, ...) { WITH_ARGUMENTS(f, vdprintf(fd, f, args)) }
int sprintf(char *text, const char *f, ...) { WITH_ARGUMENTS(f, vsprintf(text, f, args)) }
int snprintf(char *text, size_t size, const char *f, ...) { WITH_ARGUMENTS(f, vsnprintf(text, size, f, args)) }
int asprintf(char **text, const char *f, ...) { WITH_ARGUMENTS(f, vasprintf(text, f, args)) }

int complain(const char *program, const char *subject, int error)
{
    fprintf(stderr, "%s: %s: %s\n", program, subject, strerror(error));
    return 1;
}

void perror(const char *subject)
{
    if (subject && *subject)
        fprintf(stderr, "%s: %s\n", subject, strerror(errno));
    else
        fprintf(stderr, "%s\n", strerror(errno));
}
