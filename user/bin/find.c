// find : cherche dans un dossier et tous ceux qu'il contient
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <denyx/text.h>

static const char *name_wanted;
static int type_wanted = -1;

// type : DT_DIR, DT_REG...
static int search(const char *path, int type)
{
    if ((!name_wanted || fnmatch(name_wanted, base_name(path), 0) == 0)
        && (type_wanted < 0 || type_wanted == type))
        printf("%s\n", path);
    if (type != DT_DIR)
        return 0;
    int result = 0;
    DIR *d = opendir(path);
    struct dirent *e;
    if (!d)
        return complain("find", path, errno);
    while ((e = readdir(d))) {
        char *inside;
        if (asprintf(&inside, path[strlen(path) - 1] == '/' ? "%s%s" : "%s/%s", path,
                     e->d_name) < 0)
            break;
        result |= search(inside, e->d_type);
        free(inside);
    }
    closedir(d);
    return result;
}

static int wrong_use(void)
{
    fprintf(stderr, "usage: find [PATH...] [-name PATTERN] [-type f or d]\n"
               "       (quote the pattern: find / -name '*.conf')\n");
    return 2;
}

int main(int argc, char **argv)
{
    int paths = 1, result = 0;
    while (paths < argc && argv[paths][0] != '-')
        paths++;
    for (int i = paths; i < argc; i += 2) {
        if (i + 1 == argc)
            return wrong_use();
        if (strcmp(argv[i], "-name") == 0)
            name_wanted = argv[i + 1];
        else if (strcmp(argv[i], "-type") == 0 && strcmp(argv[i + 1], "f") == 0)
            type_wanted = DT_REG;
        else if (strcmp(argv[i], "-type") == 0 && strcmp(argv[i + 1], "d") == 0)
            type_wanted = DT_DIR;
        else
            return wrong_use();
    }
    if (paths == 1)
        return search(".", DT_DIR);
    for (int i = 1; i < paths; i++) {
        struct stat info;
        result |= stat(argv[i], &info) < 0 ? complain("find", argv[i], errno)
                : search(argv[i], S_ISDIR(info.st_mode) ? DT_DIR : S_ISREG(info.st_mode) ? DT_REG
                                : S_ISFIFO(info.st_mode) ? DT_FIFO : DT_CHR);
    }
    return result;
}
