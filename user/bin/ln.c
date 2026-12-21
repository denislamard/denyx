// ln : donne un deuxième nom à un fichier
//
// Les deux se valent : c'est le même contenu, et il reste tant qu'un nom existe.
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    char path[PATH_MAX];
    struct stat info;
    if (argc > 1 && strcmp(argv[1], "-s") == 0) {
        fprintf(stderr, "ln: symbolic links do not exist here yet\n");
        return 1;
    }
    if (argc != 3 || argv[1][0] == '-') {
        fprintf(stderr, "usage: ln FILE NEW_NAME   or   ln FILE DIRECTORY\n");
        return 2;
    }
    const char *to = argv[2];
    if (stat(to, &info) == 0 && S_ISDIR(info.st_mode)) {
        if (snprintf(path, sizeof(path), "%s/%s", to, base_name(argv[1])) >= (int)sizeof(path))
            return complain("ln", to, ENAMETOOLONG);
        to = path;
    }
    if (stat(argv[1], &info) < 0)
        return complain("ln", argv[1], errno);
    if (S_ISDIR(info.st_mode))
        return complain("ln", argv[1], EISDIR);
    return link(argv[1], to) < 0 ? complain("ln", to, errno) : 0;
}
