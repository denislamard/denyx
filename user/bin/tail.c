// tail : la fin des fichiers, 10 lignes ou -n LIGNES. Avec -f, attend la suite.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

static long wanted = 10;
static int many, follow;

static int work(FILE *f, const char *path)
{
    static int shown;
    if (many)
        printf("%s==> %s <==\n", shown++ ? "\n" : "", path);
    // Les dernières lignes lues tournent dans un tableau
    char **kept = malloc((size_t)(wanted + 1) * sizeof(*kept));
    size_t *lengths = malloc((size_t)(wanted + 1) * sizeof(*lengths));
    long count = 0;
    char *line = 0;
    size_t room = 0;
    ssize_t length;
    if (!kept || !lengths)
        return complain("tail", path, ENOMEM);
    while ((length = getline(&line, &room, f)) > 0) {
        if (!wanted)
            continue;
        if (count >= wanted)
            free(kept[count % wanted]);
        kept[count % wanted] = line;            // la garder, et en demander une autre
        lengths[count++ % wanted] = (size_t)length;
        line = 0;
        room = 0;
    }
    free(line);
    for (long i = count > wanted ? count - wanted : 0; i < count; i++) {
        fwrite(kept[i % wanted], 1, lengths[i % wanted], stdout);
        free(kept[i % wanted]);
    }
    free(kept);
    free(lengths);
    if (follow)
        fflush(stdout);
    // Ce qui s'ajoute ensuite : on le lit directement, sans le tampon du FILE
    while (follow) {
        static char buffer[4096];
        ssize_t n = read(fileno(f), buffer, sizeof(buffer));
        if (n < 0)
            return complain("tail", path, errno);
        if (n)
            write_all(1, buffer, (size_t)n);
        else
            sleep_ms(200);
    }
    return 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "fn:")) != -1)
        if (option == 'f')
            follow = 1;
        else if (option != 'n' || !parse_number(optarg, &wanted) || wanted < 0
                 || wanted > 1000000)
            goto wrong_use;
    many = argc - optind > 1;
    if (!many || !follow)
        return for_each_file("tail", argv + optind, work);
wrong_use:
    fprintf(stderr, "usage: tail [-n LINES] [FILE...]   or   tail -f [-n LINES] FILE\n");
    return 2;
}
