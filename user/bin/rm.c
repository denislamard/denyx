#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/text.h>

static int erase(const char *path, int recursive)
{
    struct stat info;
    if (stat(path, &info) < 0)
        return complain("rm", path, errno);
    if (!S_ISDIR(info.st_mode) || !recursive)
        return unlink(path) < 0 ? complain("rm", path, errno) : 0;
    // Effacer change la liste : on reprend au début après chaque nom
    for (;;) {
        DIR *d = opendir(path);
        if (!d)
            return complain("rm", path, errno);
        errno = 0;
        struct dirent *e = readdir(d);
        char *inside = 0;
        int error = errno;
        if (e && asprintf(&inside, "%s/%s", path, e->d_name) < 0)
            error = ENOMEM;
        closedir(d);
        if (error)
            return complain("rm", path, error);
        if (!e)
            break;
        int failed = erase(inside, 1);
        free(inside);
        if (failed)
            return failed;
    }
    return rmdir(path) < 0 ? complain("rm", path, errno) : 0;
}

int main(int argc, char **argv)
{
    int recursive = argc > 1 && strcmp(argv[1], "-r") == 0, result = 0;
    if (argc < 2 + recursive) {
        fprintf(stderr, "usage: rm [-r] FILE...\n");
        return 2;
    }
    for (int i = 1 + recursive; i < argc; i++)
        result |= erase(argv[i], recursive);
    return result;
}
