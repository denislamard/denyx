// libc/src/init.c : demander quelque chose à init, le processus 1
#include "libc.h"
#include <fcntl.h>
#include <sys/stat.h>

// Un fichier dans /run/requests. init regarde à qui il est, puis l'efface, ou lui retire
// tous ses droits pour dire non.
int ask_init(const char *action, const char *name)
{
    char path[PATH_SIZE], request[64];
    struct stat info;
    int length = snprintf(request, sizeof(request), "%s %s\n", action, name);
    snprintf(path, sizeof(path), "/run/requests/%d", getpid());
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    ssize_t written = write_all(fd, request, (size_t)length);
    close(fd);
    for (int i = 0; i < 60 && written >= 0; i++) {
        sleep_ms(50);
        if (stat(path, &info) < 0)
            return 0;
        if (!(info.st_mode & 07777)) {
            unlink(path);
            return (int)libc_fail(EPERM);
        }
    }
    unlink(path);
    return written < 0 ? -1 : (int)libc_fail(ESRCH);    // il ne répond pas
}
