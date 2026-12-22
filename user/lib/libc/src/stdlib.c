// libc/src/stdlib.c : la fin du programme, les nombres et les tris
#include "libc.h"
#include <ctype.h>
#include <limits.h>
#include <inttypes.h>
#include <math.h>
#include <signal.h>
#include <sys/wait.h>

// ── La fin ──
#define MAX_AT_EXIT 32
static void (*at_exit[MAX_AT_EXIT])(void);
static int at_exit_count;

int atexit(void (*f)(void))
{
    if (at_exit_count == MAX_AT_EXIT)
        return -1;
    at_exit[at_exit_count++] = f;
    return 0;
}

void exit(int code)
{
    while (at_exit_count > 0)
        at_exit[--at_exit_count]();
    libc_flush_all();
    _exit(code);
}

void abort(void)
{
    libc_flush_all();
    signal(SIGABRT, SIG_DFL);
    sigset_t only = 1u << SIGABRT;
    sigprocmask(SIG_UNBLOCK, &only, 0);
    raise(SIGABRT);
    _exit(127);                         // on n'arrive jamais ici
}

void __assert_fail(const char *condition, const char *file, int line, const char *function)
{
    fprintf(stderr, "%s:%d: %s: assertion failed: %s\n", file, line, function, condition);
    abort();
}

int system(const char *command)
{
    if (!command)
        return 1;                       // oui, il y a un shell
    pid_t pid = fork();
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", command, (char *)0);
        _exit(127);
    }
    int status;
    if (pid < 0)
        return -1;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return status;
}

// ── Les nombres ──
// Le cœur de strtol et des autres : la valeur absolue, son signe, et si elle déborde
static unsigned long long read_number(const char *text, char **end, int base, int *negative,
                                      int *overflow)
{
    const char *s = text;
    unsigned long long v = 0;
    int digits = 0;
    *negative = *overflow = 0;
    while (isspace((unsigned char)*s))
        s++;
    if (*s == '-' || *s == '+')
        *negative = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')
        && isxdigit((unsigned char)s[2])) {
        s += 2;
        base = 16;
    } else if (base == 0)
        base = s[0] == '0' ? 8 : 10;
    for (;; s++, digits++) {
        int d = isdigit((unsigned char)*s) ? *s - '0'
              : isalpha((unsigned char)*s) ? tolower((unsigned char)*s) - 'a' + 10 : 99;
        if (d >= base)
            break;
        if (__builtin_mul_overflow(v, (unsigned)base, &v) || __builtin_add_overflow(v, (unsigned)d, &v))
            *overflow = 1;
    }
    if (end)
        *end = (char *)(digits ? s : text);
    return v;
}

long long strtoll(const char *text, char **end, int base)
{
    int negative, overflow;
    unsigned long long v = read_number(text, end, base, &negative, &overflow);
    if (overflow || v > (unsigned long long)LLONG_MAX + negative) {
        errno = ERANGE;
        return negative ? LLONG_MIN : LLONG_MAX;
    }
    return negative ? (long long)-v : (long long)v;
}

unsigned long long strtoull(const char *text, char **end, int base)
{
    int negative, overflow;
    unsigned long long v = read_number(text, end, base, &negative, &overflow);
    if (overflow) {
        errno = ERANGE;
        return ULLONG_MAX;
    }
    return negative ? -v : v;
}

long strtol(const char *text, char **end, int base) { return strtoll(text, end, base); }
unsigned long strtoul(const char *text, char **end, int base) { return strtoull(text, end, base); }
int atoi(const char *text) { return (int)strtol(text, 0, 10); }
long atol(const char *text) { return strtol(text, 0, 10); }
long long atoll(const char *text) { return strtoll(text, 0, 10); }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long long llabs(long long v) { return v < 0 ? -v : v; }

intmax_t imaxabs(intmax_t v) { return v < 0 ? -v : v; }
imaxdiv_t imaxdiv(intmax_t n, intmax_t d) { return (imaxdiv_t){ n / d, n % d }; }
intmax_t strtoimax(const char *text, char **end, int base) { return strtol(text, end, base); }
uintmax_t strtoumax(const char *text, char **end, int base) { return strtoul(text, end, base); }

// En C, la division entière arrondit vers zéro : -7 / 2 = -3, reste -1
div_t div(int n, int d) { return (div_t){ n / d, n % d }; }
ldiv_t ldiv(long n, long d) { return (ldiv_t){ n / d, n % d }; }
lldiv_t lldiv(long long n, long long d) { return (lldiv_t){ n / d, n % d }; }

// ── Les nombres à virgule ──
// « 3.14 », « -2e10 », « .5 », « inf », « nan ». Le calcul se fait en deux temps :
//   1. les chiffres, sans la virgule, dans un entier de 64 bits : 19 chiffres y tiennent
//      exactement. On note à part de combien la virgule est décalée (« 3.14 » = 314, -2).
//   2. une seule multiplication ou division par une puissance de dix, en long double :
//      ce type a 64 bits pour les chiffres, soit 11 de plus qu'un double.
// Jusqu'à 10 puissance 27, la puissance de dix est exacte elle aussi : le résultat est
// alors le long double le plus proche du texte, et presque toujours le double le plus
// proche (il faudrait tomber pile entre deux doubles, à ces 11 bits près, pour se tromper
// du dernier bit). Au-delà de 19 chiffres ou de 10 puissance 27, l'erreur reste de cet
// ordre. Un compilateur en a besoin : avec lui, 0.1 doit être le même nombre partout.
static const long double exact_tens[] = {
    1e0L, 1e1L, 1e2L, 1e3L, 1e4L, 1e5L, 1e6L, 1e7L, 1e8L, 1e9L, 1e10L, 1e11L, 1e12L, 1e13L,
    1e14L, 1e15L, 1e16L, 1e17L, 1e18L, 1e19L, 1e20L, 1e21L, 1e22L, 1e23L, 1e24L, 1e25L,
    1e26L, 1e27L,
};
// 10 puissance 1, 2, 4, 8... : en les combinant, on atteint n'importe quelle puissance
static const long double binary_tens[] = {
    1e1L, 1e2L, 1e4L, 1e8L, 1e16L, 1e32L, 1e64L, 1e128L, 1e256L, 1e512L, 1e1024L, 1e2048L,
    1e4096L,
};

static int same_letters(const char *s, const char *word)
{
    for (; *word; s++, word++)
        if (tolower((unsigned char)*s) != *word)
            return 0;
    return 1;
}

static int hex_value(char c)
{
    return isdigit((unsigned char)c) ? c - '0' : tolower((unsigned char)c) - 'a' + 10;
}

static long double parse_decimal(const char *text, char **end)
{
    const char *s = text;
    uint64_t digits = 0;
    int kept = 0, any = 0, negative = 0;
    long exponent = 0;                  // le nombre vaut digits × 10 puissance exponent
    long double v;
    while (isspace((unsigned char)*s))
        s++;
    if (*s == '-' || *s == '+')
        negative = *s++ == '-';
    if (same_letters(s, "inf")) {
        s += same_letters(s, "infinity") ? 8 : 3;
        v = 1e4096L * 1e4096L;          // trop grand : l'infini
        goto done;
    }
    if (same_letters(s, "nan")) {
        // « Pas un nombre » s'écrit avec l'exposant le plus grand, et des chiffres qui ne
        // sont pas ceux de l'infini
        union {
            long double value;
            struct {
                uint64_t digits;
                uint16_t sign_exponent;
            } parts;
        } nan = { .parts = { 3ull << 62, 0x7FFF } };
        s += 3;
        v = nan.value;
        goto done;
    }
    // En base 16 : « 0x1.8p3 » vaut 1,5 × 2 puissance 3. Les chiffres sont exacts : seul
    // l'exposant de 2 change, par ldexpl.
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')
        && (isxdigit((unsigned char)s[2]) || (s[2] == '.' && isxdigit((unsigned char)s[3])))) {
        long binary = 0;                // le nombre vaut digits × 2 puissance binary
        for (s += 2; isxdigit((unsigned char)*s); s++)
            if (digits >> 60 == 0)
                digits = digits << 4 | (uint64_t)hex_value(*s);
            else
                binary += 4;            // un chiffre de trop (l'arrondi est vers zéro)
        if (*s == '.')
            for (s++; isxdigit((unsigned char)*s); s++)
                if (digits >> 60 == 0) {
                    digits = digits << 4 | (uint64_t)hex_value(*s);
                    binary -= 4;
                }
        if ((*s == 'p' || *s == 'P')
            && isdigit((unsigned char)s[s[1] == '-' || s[1] == '+' ? 2 : 1])) {
            char *after;
            long e = strtol(s + 1, &after, 10);
            s = after;
            binary += e > 100000 ? 100000 : e < -100000 ? -100000 : e;
        }
        v = ldexpl((long double)digits, (int)binary);
        goto done;
    }
    for (; isdigit((unsigned char)*s); s++, any = 1)
        if (kept < 19) {
            digits = digits * 10 + (uint64_t)(*s - '0');
            kept += digits != 0;        // les zéros du début ne prennent pas de place
        } else
            exponent++;                 // un chiffre de trop : on l'oublie, mais il compte
    if (*s == '.')
        for (s++; isdigit((unsigned char)*s); s++, any = 1)
            if (kept < 19) {
                digits = digits * 10 + (uint64_t)(*s - '0');
                kept += digits != 0;
                exponent--;
            }
    if (!any) {
        if (end)
            *end = (char *)text;
        return 0;
    }
    // « e » doit être suivi d'un nombre : dans « 2em », il ne fait pas partie du nombre
    if ((*s == 'e' || *s == 'E')
        && isdigit((unsigned char)s[s[1] == '-' || s[1] == '+' ? 2 : 1])) {
        char *after;
        long e = strtol(s + 1, &after, 10);
        s = after;
        exponent += e > 100000 ? 100000 : e < -100000 ? -100000 : e;
    }
    v = (long double)digits;
    long n = exponent < 0 ? -exponent : exponent;
    if (n > 5000)
        n = 5000;                       // de toute façon l'infini, ou zéro
    if (!digits)
        ;
    else if (n <= 27)
        v = exponent < 0 ? v / exact_tens[n] : v * exact_tens[n];
    else
        for (int bit = 0; n; n >>= 1, bit++)
            if (n & 1)
                v = exponent < 0 ? v / binary_tens[bit] : v * binary_tens[bit];
done:
    if (end)
        *end = (char *)s;
    return negative ? -v : v;
}

long double strtold(const char *text, char **end) { return parse_decimal(text, end); }

// Trop grand pour un double : l'infini, et errno = ERANGE
double strtod(const char *text, char **end)
{
    long double v = parse_decimal(text, end);
    double d = (double)v;
    if (d - d != 0 && v - v == 0)       // « d - d » ne vaut pas 0 pour l'infini
        errno = ERANGE;
    return d;
}

float strtof(const char *text, char **end)
{
    long double v = parse_decimal(text, end);
    float f = (float)v;
    if (f - f != 0 && v - v == 0)
        errno = ERANGE;
    return f;
}

double atof(const char *text) { return strtod(text, 0); }

// Un générateur simple (xorshift) : assez pour des jeux, pas pour des secrets
static unsigned long long seed = 88172645463325252ull;
void srand(unsigned s) { seed = s ? s : 88172645463325252ull; }

int rand(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (int)(seed >> 33);
}

// ── Les tris ──
static void swap(char *a, char *b, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        char t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

// Tri par tas (« heapsort ») : toujours rapide, sans mémoire en plus. Les éléments forment
// un arbre où chaque parent est plus grand que ses enfants ; le plus grand est donc en
// tête : on le met à la fin, puis on recommence avec le reste.
static void sift_down(char *base, size_t start, size_t count, size_t size,
                      int (*compare)(const void *, const void *))
{
    size_t parent = start;
    for (;;) {
        size_t child = 2 * parent + 1;
        if (child >= count)
            return;
        if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0)
            child++;
        if (compare(base + parent * size, base + child * size) >= 0)
            return;
        swap(base + parent * size, base + child * size, size);
        parent = child;
    }
}

void qsort(void *list, size_t count, size_t size, int (*compare)(const void *, const void *))
{
    char *base = list;
    if (count < 2)
        return;
    for (size_t i = count / 2; i-- > 0;)
        sift_down(base, i, count, size, compare);
    for (size_t end = count - 1; end > 0; end--) {
        swap(base, base + end * size, size);
        sift_down(base, 0, end, size, compare);
    }
}

void *bsearch(const void *key, const void *list, size_t count, size_t size,
              int (*compare)(const void *, const void *))
{
    const char *base = list;
    while (count) {
        const char *middle = base + count / 2 * size;
        int c = compare(key, middle);
        if (c == 0)
            return (void *)middle;
        if (c > 0) {
            base = middle + size;
            count -= count / 2 + 1;
        } else
            count /= 2;
    }
    return 0;
}
