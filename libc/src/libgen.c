// libc/src/libgen.c : couper un chemin en dossier et nom
//
//   chemin         dirname    basename
//   /usr/lib       /usr       lib
//   /usr/          /          usr
//   usr            .          usr
//   /              /          /
// Les deux peuvent modifier le texte donné : en passer une copie s'il sert encore.
#include <libgen.h>
#include <string.h>

// Retire les / de la fin, sauf le premier caractère
static size_t trim(char *path)
{
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/')
        path[--n] = 0;
    return n;
}

char *basename(char *path)
{
    if (!path || !*path)
        return ".";
    trim(path);
    char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

char *dirname(char *path)
{
    if (!path || !*path)
        return ".";
    trim(path);
    char *slash = strrchr(path, '/');
    if (!slash)
        return ".";
    while (slash > path && slash[-1] == '/')
        slash--;
    if (slash == path)
        return "/";
    *slash = 0;
    return path;
}
