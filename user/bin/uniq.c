// uniq : une seule fois les lignes identiques qui se suivent (donc après sort)
//   -c   dit combien de fois     -d   seulement celles qui sont répétées
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/text.h>

static int show_count, only_repeated;

static void show(const char *line, long times)
{
    if (!times || (only_repeated && times < 2))
        return;
    if (show_count)
        printf("%7ld %s\n", times, line);
    else
        printf("%s\n", line);
}

static int work(FILE *f, const char *path)
{
    char *last = 0, *line = 0;
    size_t room = 0;
    long times = 0;
    (void)path;
    while (getline(&line, &room, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        if (times && strcmp(last, line) == 0) {
            times++;
            continue;
        }
        show(last, times);
        free(last);
        last = line;                    // la garder, et en demander une autre
        line = 0;
        room = 0;
        times = 1;
    }
    show(last, times);
    free(last);
    free(line);
    return 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "cd")) != -1)
        if (option == 'c')
            show_count = 1;
        else if (option == 'd')
            only_repeated = 1;
        else {
            fprintf(stderr, "usage: uniq [-c] [-d] [FILE]\n");
            return 2;
        }
    return for_each_file("uniq", argv + optind, work);
}
