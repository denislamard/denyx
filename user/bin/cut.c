// cut : garde une partie de chaque ligne
//   cut -d : -f 1,3   les champs 1 et 3, séparés par « : » (une tabulation sans -d)
//   cut -c 1-5        les caractères 1 à 5. « 3- » va jusqu'à la fin.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <denyx/text.h>

static const char *ranges;
static int by_character;
static uint32_t separator = '\t';

static int is_wanted(long n)
{
    for (const char *s = ranges; *s;) {
        long first = 0, last = 0;
        int has_first = 0, has_last = 0;
        for (; *s >= '0' && *s <= '9'; s++, has_first = 1)
            first = first * 10 + *s - '0';
        if (*s == '-') {
            for (s++; *s >= '0' && *s <= '9'; s++, has_last = 1)
                last = last * 10 + *s - '0';
            if (n >= first && (!has_last || n <= last))
                return 1;
        } else if (has_first && n == first)
            return 1;
        s += *s == ',';
    }
    return 0;
}

static int valid(const char *s)         // 1,3-5,7-
{
    for (;;) {
        int digits = 0;
        for (; *s >= '0' && *s <= '9'; s++)
            digits++;
        if (*s == '-')
            for (s++; *s >= '0' && *s <= '9'; s++)
                digits++;
        if (!digits || digits > 18 || (*s && *s != ','))
            return 0;
        if (!*s++)
            return 1;
    }
}

static int work(FILE *f, const char *path)
{
    char *line = 0;
    size_t room = 0;
    ssize_t length;
    (void)path;
    while ((length = getline(&line, &room, f)) > 0) {
        if (line[length - 1] == '\n')
            line[--length] = 0;
        // Ce qu'on garde est plus court : il prend la place du début de la ligne
        char *to = line;
        const char *s = line;
        long n = 1;
        int shown = !by_character && is_wanted(1), separated = by_character;
        for (const char *start = s; *s; start = s) {
            uint32_t c = next_character(&s);
            if (!by_character && c == separator) {
                separated = 1;
                if (is_wanted(++n) && shown++)
                    while (start < s)
                        *to++ = *start++;
                continue;
            }
            if (is_wanted(n))
                while (start < s)
                    *to++ = *start++;
            n += by_character;
        }
        if (separated)                  // sans séparateur, la ligne reste entière
            *to = 0;
        else
            to = line + length;
        *to++ = '\n';
        fwrite(line, 1, (size_t)(to - line), stdout);
    }
    free(line);
    return 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "d:f:c:")) != -1) {
        const char *s = optarg;
        if (option == 'd' && *s) {
            separator = next_character(&s);
            if (!*s)
                continue;
        }
        if ((option != 'f' && option != 'c') || ranges || !valid(optarg))
            goto wrong_use;
        ranges = optarg;
        by_character = option == 'c';
    }
    if (ranges)
        return for_each_file("cut", argv + optind, work);
wrong_use:
    fprintf(stderr, "usage: cut [-d SEPARATOR] -f LIST [FILE...]   or   cut -c LIST [FILE...]\n"
               "       LIST: 2   1,3   2-4   3-\n");
    return 2;
}
