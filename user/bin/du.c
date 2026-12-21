// du : la place que prennent les dossiers, en Ko
//   -h   en Mo ou en Go si c'est plus lisible      -s   seulement le total
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/text.h>

static int readable, only_total, failed;

static uint64_t measure(const char *path, int top)
{
    struct stat info;
    if (stat(path, &info) < 0) {
        failed |= complain("du", path, errno);
        return 0;
    }
    uint64_t total = (uint64_t)info.st_blocks * 512;
    int directory = S_ISDIR(info.st_mode);
    if (directory) {
        DIR *d = opendir(path);
        struct dirent *e;
        if (!d)
            failed |= complain("du", path, errno);
        while (d && (e = readdir(d))) {
            char *inside;
            if (asprintf(&inside, path[strlen(path) - 1] == '/' ? "%s%s" : "%s/%s", path,
                         e->d_name) < 0)
                break;
            total += measure(inside, 0);
            free(inside);
        }
        if (d)
            closedir(d);
    }
    if (top || (directory && !only_total)) {
        char text[24];
        if (readable)
            size_text(text, sizeof(text), total);
        else
            snprintf(text, sizeof(text), "%lu", (unsigned long)((total + 1023) / 1024));
        printf("%9s  %s\n", text, path);
    }
    return total;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "hs")) != -1)
        if (option == 'h')
            readable = 1;
        else if (option == 's')
            only_total = 1;
        else {
            fprintf(stderr, "usage: du [-h] [-s] [PATH...]\n");
            return 2;
        }
    if (optind == argc)
        measure(".", 1);
    for (int i = optind; i < argc; i++)
        measure(argv[i], 1);
    return failed;
}
