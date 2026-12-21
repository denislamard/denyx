// tr : remplace des caractères : tr a-z A-Z
//   -d   les efface     -s   n'en garde qu'un quand ils se répètent
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <denyx/text.h>

#define MAX_SET 4096

struct set {
    uint32_t characters[MAX_SET];
    int count;
};

static uint32_t next(const char **s)
{
    if (**s != '\\' || !(*s)[1])
        return next_character(s);
    ++*s;
    uint32_t c = next_character(s);
    return c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c;
}

static int parse(struct set *set, const char *s)
{
    while (*s) {
        uint32_t first = next(&s), last = first;
        if (*s == '-' && s[1]) {        // a-z
            s++;
            last = next(&s);
        }
        for (uint32_t c = first; c <= last; c++) {
            if (set->count == MAX_SET)
                return 0;
            set->characters[set->count++] = c;
        }
        if (last < first)
            return 0;
    }
    return 1;
}

static int find(const struct set *set, uint32_t c)
{
    for (int i = 0; i < set->count; i++)
        if (set->characters[i] == c)
            return i;
    return -1;
}

int main(int argc, char **argv)
{
    static struct set from, to;
    int option, erase = 0, squeeze = 0;
    while ((option = getopt(argc, argv, "ds")) != -1) {
        erase |= option == 'd';
        squeeze |= option == 's';
        if (option == '?')
            goto wrong_use;
    }
    char **sets = argv + optind;
    int count = argc - optind;
    if (count < 1 || count > 2 || (count == 1 && !erase && !squeeze) || (count == 2 && erase)
        || !parse(&from, sets[0]) || (count == 2 && (!parse(&to, sets[1]) || !to.count)))
        goto wrong_use;

    uint32_t last = 0;
    char *line = 0;
    size_t room = 0;
    ssize_t length;
    while ((length = getline(&line, &room, stdin)) > 0) {
        // Un caractère peut s'allonger, « e » en « é » : jusqu'à 4 octets
        char *out = malloc(4 * ((size_t)length + 1)), *end = out;
        if (!out)
            return complain("tr", "input", ENOMEM);
        for (const char *s = line; s < line + length;) {
            uint32_t c = next_character(&s);
            int place = find(&from, c);
            if (place >= 0 && erase)
                continue;
            if (place >= 0 && to.count) // plus court, son dernier caractère se répète
                c = to.characters[place < to.count ? place : to.count - 1];
            if (squeeze && c == last && place >= 0)
                continue;
            last = c;
            end += put_character(c, end);
        }
        fwrite(out, 1, (size_t)(end - out), stdout);
        free(out);
    }
    free(line);
    return ferror(stdin) ? complain("tr", "input", errno) : 0;
wrong_use:
    fprintf(stderr, "usage: tr [-s] SET NEW_SET   or   tr -d SET   or   tr -s SET\n"
               "       SET: abc   a-z   '\\n'\n");
    return 2;
}
