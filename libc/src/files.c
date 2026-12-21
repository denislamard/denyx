// libc/src/files.c : faire la même chose pour plusieurs fichiers
#include "libc.h"
#include <dirent.h>
#include <sys/stat.h>

int for_each_file(const char *program, char **paths, int (*work)(FILE *f, const char *name))
{
    static char *input[] = { "-", 0 };
    int result = 0;
    for (paths = *paths ? paths : input; *paths; paths++) {
        int standard = strcmp(*paths, "-") == 0;
        FILE *f = standard ? stdin : fopen(*paths, "r");
        if (!f) {
            result |= complain(program, *paths, errno);
            continue;
        }
        errno = 0;
        result |= work(f, standard ? "(input)" : *paths);
        if (ferror(f))
            result |= complain(program, *paths, errno ? errno : EIO);
        if (standard)
            clearerr(f);
        else
            fclose(f);
    }
    return result;
}

int for_all_files(const char *program, const char *path,
                  int (*work)(const char *path, const struct stat *s))
{
    struct stat s;
    if (stat(path, &s) < 0)
        return complain(program, path, errno);
    int result = work(path, &s);
    if (!S_ISDIR(s.st_mode))
        return result;
    DIR *d = opendir(path);
    if (!d)
        return complain(program, path, errno);
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d))) {
        char *inside;
        if (asprintf(&inside, path[strlen(path) - 1] == '/' ? "%s%s" : "%s/%s", path,
                     e->d_name) < 0) {
            errno = ENOMEM;
            break;
        }
        result |= for_all_files(program, inside, work);
        free(inside);
        errno = 0;
    }
    int error = errno;
    closedir(d);
    return error ? complain(program, path, error) : result;
}
