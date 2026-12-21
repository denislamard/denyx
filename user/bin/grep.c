// grep : les lignes qui contiennent un motif
//   -i   sans distinguer les majuscules (é et É compris)
//   -v   celles qui ne le contiennent pas      -n   avec leur numéro
//   -c   seulement combien                     -q   seulement le résultat, pour if
//   -r   dans tous les fichiers d'un dossier   -F   le motif est un simple texte
//
// Ce qu'on peut écrire dans un motif : voir pattern.c dans la libc, qui cherche.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/text.h>

static struct pattern pattern;
static int inverted, numbered, only_count, quiet, recursive;
static int many, found_any;

static int work(FILE *f, const char *path)
{
    long number = 0, count = 0;
    char *line = 0;
    size_t room = 0;
    while (getline(&line, &room, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        number++;
        const char *start, *end;
        if (find_pattern(&pattern, line, line, &start, &end) == inverted)
            continue;
        found_any = 1;
        count++;
        if (quiet)
            break;
        if (only_count)
            continue;
        if (many)
            printf("%s:", path);
        if (numbered)
            printf("%ld:", number);
        printf("%s\n", line);
    }
    free(line);
    if (only_count && !quiet)
        printf(many ? "%s:%ld\n" : "%s%ld\n", many ? path : "", count);
    return 0;
}

static int search(char *path)
{
    struct stat info;
    if (strcmp(path, "-") == 0 || stat(path, &info) < 0 || !S_ISDIR(info.st_mode))
        return for_each_file("grep", (char *[]){ path, 0 }, work);
    if (!recursive)
        return complain("grep", path, EISDIR);
    int result = 0;
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char *inside;
        if (asprintf(&inside, path[strlen(path) - 1] == '/' ? "%s%s" : "%s/%s", path,
                     e->d_name) < 0)
            break;
        if (e->d_type != DT_CHR)        // /dev/zero n'a pas de fin
            result |= search(inside);
        free(inside);
    }
    if (d)
        closedir(d);
    return result;
}

int main(int argc, char **argv)
{
    int option, result = 0;
    while ((option = getopt(argc, argv, "ivncqrF")) != -1)
        switch (option) {
        case 'i': pattern.ignore_case = 1; break;
        case 'v': inverted = 1; break;
        case 'n': numbered = 1; break;
        case 'c': only_count = 1; break;
        case 'q': quiet = 1; break;
        case 'r': recursive = 1; break;
        case 'F': pattern.plain = 1; break;
        default: goto wrong_use;
        }
    if (optind == argc)
        goto wrong_use;
    pattern.text = argv[optind++];
    many = argc - optind > 1 || recursive;
    char here[] = ".", input[] = "-";
    if (optind == argc)
        result = search(recursive ? here : input);
    for (int i = optind; i < argc; i++)
        result |= search(argv[i]);
    return result ? 2 : !found_any;     // 1 : rien trouvé
wrong_use:
    fprintf(stderr, "usage: grep [-i] [-v] [-n] [-c] [-q] [-r] [-F] PATTERN [FILE...]\n");
    return 2;
}
