// libc/src/pattern.c : chercher un texte ou un motif dans une ligne
#include "libc.h"

static uint32_t fold(const struct pattern *w, uint32_t c)
{
    if (w->ignore_case && ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)))
        return c + 32;                  // de À à Þ aussi, les minuscules sont 32 plus loin
    return c;
}

// Un morceau de motif qui prend un caractère : « x », « \\x », « . » ou « [...] »
static const char *piece_end(const char *p)
{
    if (*p == '\\' && p[1])
        p++;
    else if (*p == '[') {
        const char *q = p + 1 + (p[1] == '^');
        if (*q == ']')                  // [] ] : le premier « ] » est un caractère
            q++;
        while (*q && *q != ']')
            q++;
        if (*q)
            return q + 1;
    }
    next_character(&p);
    return p;
}

static int in_set(const struct pattern *w, const char *p, const char *end, uint32_t c)
{
    int no = p[1] == '^', yes = 0;
    for (p += 1 + no; p < end - 1;) {
        uint32_t first = next_character(&p), last = first;
        if (*p == '-' && p + 1 < end - 1) {
            p++;
            last = next_character(&p);
        }
        yes |= (c >= first && c <= last) || (c >= fold(w, first) && c <= fold(w, last))
            || (w->ignore_case && c >= 'a' && c <= 'z' && c - 32 >= first && c - 32 <= last);
    }
    return yes != no;
}

static int takes(const struct pattern *w, const char *p, const char *end, uint32_t c)
{
    if (*p == '.')
        return 1;
    if (*p == '[' && end > p + 1)
        return in_set(w, p, end, c);
    if (*p == '\\' && end > p + 1)
        p++;
    return fold(w, next_character(&p)) == c;
}

// Renvoie où finit ce qui correspond au motif p à partir de s, ou 0
static const char *match_here(const struct pattern *w, const char *p, const char *s)
{
    while (*p) {
        if (*p == '$' && !p[1])
            return *s ? 0 : s;
        const char *end = piece_end(p);
        if (*end == '*' || *end == '+' || *end == '?') {
            // Autant que possible, puis un de moins à chaque échec
            long most = *end == '?' ? 1 : 1L << 40, least = *end == '+', n = 0;
            const char *t = s, *found;
            while (n < most && *t) {
                const char *after = t;
                if (!takes(w, p, end, fold(w, next_character(&after))))
                    break;
                t = after;
                n++;
            }
            for (; n >= least; n--) {
                if ((found = match_here(w, end + 1, t)))
                    return found;
                for (t -= n > 0; n > 0 && t > s && (*t & 0xC0) == 0x80;)
                    t--;
            }
            return 0;
        }
        if (!*s || !takes(w, p, end, fold(w, next_character(&s))))
            return 0;
        p = end;
    }
    return s;
}

static const char *same_start(const struct pattern *w, const char *s)
{
    for (const char *p = w->text; *p;)
        if (!*s || fold(w, next_character(&p)) != fold(w, next_character(&s)))
            return 0;
    return s;
}

int find_pattern(const struct pattern *w, const char *line, const char *from,
                 const char **start, const char **end)
{
    int at_start = !w->plain && *w->text == '^';
    for (const char *s = from; !at_start || s == line; next_character(&s)) {
        *start = s;
        if ((*end = w->plain ? same_start(w, s) : match_here(w, w->text + at_start, s)))
            return 1;
        if (!*s)
            break;
    }
    return 0;
}

int has_capital(const char *s)
{
    const struct pattern all = { .ignore_case = 1 };
    while (*s) {
        uint32_t c = next_character(&s);
        if (fold(&all, c) != c)
            return 1;
    }
    return 0;
}
