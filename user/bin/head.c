// head : le début des fichiers, 10 lignes ou -n LIGNES
#include <stdio.h>
#include <unistd.h>
#include <denyx/text.h>

static long wanted = 10;
static int many;

static int work(FILE *f, const char *path)
{
    static int shown;
    if (many)
        printf("%s==> %s <==\n", shown++ ? "\n" : "", path);
    for (long i = 0; i < wanted; i++) {
        int c;
        while ((c = getc(f)) != EOF && c != '\n')
            putchar(c);
        if (c == EOF)
            break;
        putchar('\n');
    }
    return 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "n:")) != -1)
        if (option != 'n' || !parse_number(optarg, &wanted) || wanted < 0) {
            fprintf(stderr, "usage: head [-n LINES] [FILE...]\n");
            return 2;
        }
    many = argc - optind > 1;
    return for_each_file("head", argv + optind, work);
}
