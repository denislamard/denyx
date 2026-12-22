// libc/src/getopt.c : les options d'une commande, « -n 5 -r fichier »
#include "libc.h"

char *optarg;
int optind = 1, opterr = 1, optopt;

int getopt(int argc, char *const argv[], const char *known)
{
    static const char *rest = "";       // « -la » : il reste « a »
    static int last_optind = 1;
    if (optind != last_optind || optind == 0) {     // quelqu'un a remis à zéro
        rest = "";
        optind = optind ? optind : 1;
    }
    if (!*rest) {
        if (optind >= argc || argv[optind][0] != '-' || !argv[optind][1]) {
            last_optind = optind;
            return -1;                  // « - » seul est un nom
        }
        rest = argv[optind++] + 1;
        if (strcmp(rest, "-") == 0) {   // « -- » : la suite n'a plus d'options
            rest = "";
            last_optind = optind;
            return -1;
        }
    }
    char c = *rest++;
    const char *place = c == ':' ? 0 : strchr(known, c);
    int quiet = !opterr || known[0] == ':';
    optopt = c;
    if (!place) {
        if (!quiet)
            fprintf(stderr, "%s: unknown option -%c\n", base_name(argv[0]), c);
        last_optind = optind;
        return '?';
    }
    if (place[1] == ':') {
        if (!*rest && optind == argc) {
            if (!quiet)
                fprintf(stderr, "%s: option -%c needs a value\n", base_name(argv[0]), c);
            last_optind = optind;
            return known[0] == ':' ? ':' : '?';
        }
        optarg = (char *)(*rest ? rest : argv[optind++]);   // -n5 ou -n 5
        rest = "";
    }
    last_optind = optind;
    return c;
}
