// sort : met les lignes dans l'ordre
//   -n   comme des nombres     -r   à l'envers     -u   sans les doublons
//   -k N d'après le N-ième mot de la ligne et la suite
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/text.h>

static const char **lines;
static size_t count, room;
static int numbers, reverse, unique;
static long field = 1;

static const char *key(const char *s)
{
    for (long i = 1; i < field; i++) {
        while (*s == ' ' || *s == '\t')
            s++;
        while (*s && *s != ' ' && *s != '\t')
            s++;
    }
    while ((numbers || field > 1) && (*s == ' ' || *s == '\t'))
        s++;
    return s;
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int is_zero(const char *s)
{
    for (s += *s == '-'; is_digit(*s) || *s == '.'; s++)
        if (*s != '0' && *s != '.')
            return 0;
    return 1;
}

// Compare deux nombres aussi longs qu'on veut, chiffre par chiffre. Un texte vaut 0.
static int compare_numbers(const char *a, const char *b)
{
    int below = *a == '-' && !is_zero(a), other_below = *b == '-' && !is_zero(b);
    if (below != other_below)
        return below ? -1 : 1;
    size_t n = 0, m = 0;
    for (a += *a == '-'; *a == '0'; a++)
        ;
    for (b += *b == '-'; *b == '0'; b++)
        ;
    while (is_digit(a[n]))
        n++;
    while (is_digit(b[m]))
        m++;
    int order = n != m ? (n < m ? -1 : 1) : memcmp(a, b, n);
    a += n;
    b += m;
    if (!order && (*a == '.' || *b == '.')) {   // 1.25 avant 1.5, et 1 = 1.0
        a += *a == '.';
        b += *b == '.';
        while (!order && (is_digit(*a) || is_digit(*b)))
            order = (is_digit(*a) ? *a++ : '0') - (is_digit(*b) ? *b++ : '0');
    }
    return below ? -order : order;
}

static int compare(const char *a, const char *b)
{
    int order = numbers ? compare_numbers(key(a), key(b)) : strcmp(key(a), key(b));
    if (!order && !unique)              // à égalité, toute la ligne décide
        order = strcmp(a, b);
    return reverse ? -order : order;
}

static int work(FILE *f, const char *path)
{
    char *line = 0;
    size_t size = 0;
    while (getline(&line, &size, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        if (count == room) {
            const char **more = realloc(lines, (room = 2 * room + 256) * sizeof(*more));
            if (!more)
                return complain("sort", path, ENOMEM);
            lines = more;
        }
        lines[count++] = line;          // la garder, et en demander une autre
        line = 0;
        size = 0;
    }
    free(line);
    return 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "nruk:")) != -1)
        if (option == 'n')
            numbers = 1;
        else if (option == 'r')
            reverse = 1;
        else if (option == 'u')
            unique = 1;
        else if (option != 'k' || !parse_number(optarg, &field) || field < 1) {
            fprintf(stderr, "usage: sort [-n] [-r] [-u] [-k WORD] [FILE...]\n");
            return 2;
        }
    int result = for_each_file("sort", argv + optind, work);
    if (!sort(lines, count, compare))
        return complain("sort", "lines", ENOMEM);
    for (size_t i = 0; i < count; i++)
        if (!unique || !i || compare(lines[i - 1], lines[i]))
            printf("%s\n", lines[i]);
    return result;
}
