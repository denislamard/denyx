// libc/src/stdlib.c : la fin du programme, les nombres et les tris
#include "libc.h"
#include <ctype.h>
#include <limits.h>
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

// « 3.14 », « -2e10 », « .5 » : chiffre par chiffre, assez juste pour l'usage courant
double strtod(const char *text, char **end)
{
    const char *s = text;
    double v = 0, scale = 1;
    int negative = 0, digits = 0;
    while (isspace((unsigned char)*s))
        s++;
    if (*s == '-' || *s == '+')
        negative = *s++ == '-';
    for (; isdigit((unsigned char)*s); s++, digits++)
        v = v * 10 + (*s - '0');
    if (*s == '.')
        for (s++; isdigit((unsigned char)*s); s++, digits++)
            v += (*s - '0') * (scale /= 10);
    if (digits && (*s == 'e' || *s == 'E')) {
        char *after;
        long e = strtol(s + 1, &after, 10);
        if (after != s + 1) {
            s = after;
            for (; e > 0 && v < 1e308; e--)
                v *= 10;
            for (; e < 0 && v > 0; e++)
                v /= 10;
        }
    }
    if (end)
        *end = (char *)(digits ? s : text);
    return negative ? -v : v;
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
