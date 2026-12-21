// libc/src/dirent.c : lire un dossier
//
// Un dossier s'ouvre comme un fichier. Le noyau en donne une entrée à chaque appel
// (SYS_LIST), qu'on recopie dans une struct dirent.
#include "libc.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

struct directory {
    int fd;
    struct dirent entry;
};

DIR *opendir(const char *path)
{
    struct stat s;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    DIR *d = 0;
    if (fstat(fd, &s) < 0)
        ;
    else if (!S_ISDIR(s.st_mode))
        errno = ENOTDIR;
    else if (!(d = malloc(sizeof(*d))))
        errno = ENOMEM;
    if (!d) {
        int error = errno;
        close(fd);
        errno = error;
        return 0;
    }
    d->fd = fd;
    return d;
}

struct dirent *readdir(DIR *d)
{
    static const unsigned char types[] = {
        [NODE_FILE] = DT_REG, [NODE_DIRECTORY] = DT_DIR, [NODE_DEVICE] = DT_CHR,
        [NODE_PIPE] = DT_FIFO, [NODE_SOCKET] = DT_SOCK,
    };
    struct directory_entry e;
    if (libc_result(syscall(SYS_LIST, d->fd, (long)&e, 0)) <= 0)
        return 0;
    memset(&d->entry, 0, sizeof(d->entry));
    d->entry.d_type = e.type <= NODE_SOCKET ? types[e.type] : DT_UNKNOWN;
    memcpy(d->entry.d_name, e.name, sizeof(d->entry.d_name));
    d->entry.d_name[sizeof(d->entry.d_name) - 1] = 0;
    return &d->entry;
}

int closedir(DIR *d)
{
    int result = close(d->fd);
    free(d);
    return result;
}

int dirfd(DIR *d) { return d->fd; }
