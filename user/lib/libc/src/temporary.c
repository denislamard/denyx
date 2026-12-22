// libc/src/temporary.c : les fichiers temporaires (mkstemp, mkdtemp, tmpfile, tmpnam)
//
// Un nom libre se trouve en essayant : six lettres changeantes, puis O_EXCL pour que la
// création échoue si un autre programme a pris le même nom entre-temps.
#include "libc.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>

// Six caractères différents à chaque appel : le numéro du processus, un compteur et
// l'horloge, mélangés
static void fill_letters(char *x)
{
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    static unsigned long counter;
    unsigned long v = (unsigned long)getpid() * 2654435761u + ++counter * 40503u
                    + (unsigned long)clock();
    for (int i = 0; i < 6; i++) {
        v = v * 6364136223846793005ul + 1442695040888963407ul;
        x[i] = letters[(v >> 33) % 36];
    }
}

// Les six X de la fin, ou 0 si le modèle ne finit pas ainsi
static char *last_six(char *pattern)
{
    size_t n = strlen(pattern);
    if (n < 6 || strcmp(pattern + n - 6, "XXXXXX")) {
        errno = EINVAL;
        return 0;
    }
    return pattern + n - 6;
}

int mkstemp(char *pattern)
{
    char *x = last_six(pattern);
    if (!x)
        return -1;
    for (int tries = 0; tries < 100; tries++) {
        fill_letters(x);
        int fd = open(pattern, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST)
            return fd;
    }
    return -1;
}

char *mkdtemp(char *pattern)
{
    char *x = last_six(pattern);
    if (!x)
        return 0;
    for (int tries = 0; tries < 100; tries++) {
        fill_letters(x);
        if (mkdir(pattern, 0700) == 0)
            return pattern;
        if (errno != EEXIST)
            return 0;
    }
    return 0;
}

FILE *tmpfile(void)
{
    char name[] = P_tmpdir "/tmpXXXXXX";
    int fd = mkstemp(name);
    if (fd < 0)
        return 0;
    unlink(name);                       // il reste là tant qu'il est ouvert
    FILE *f = fdopen(fd, "w+");
    if (!f)
        close(fd);
    return f;
}

char *tmpnam(char *to)
{
    static char kept[L_tmpnam];
    char *name = to ? to : kept;
    struct stat info;
    for (int tries = 0; tries < 100; tries++) {
        strcpy(name, P_tmpdir "/tmpXXXXXX");
        fill_letters(name + strlen(name) - 6);
        if (stat(name, &info) < 0 && errno == ENOENT)
            return name;
    }
    return 0;
}
