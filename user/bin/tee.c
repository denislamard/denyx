// tee : copie ce qu'il reçoit à l'écran et dans des fichiers (-a : à la suite)
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    static char buffer[32768];
    int option, flags = O_TRUNC, result = 0;
    while ((option = getopt(argc, argv, "a")) != -1) {
        if (option != 'a') {
            fprintf(stderr, "usage: tee [-a] FILE...\n");
            return 2;
        }
        flags = O_APPEND;
    }
    int count = argc - optind;
    int *fds = malloc((size_t)(count + 1) * sizeof(*fds));
    if (!fds)
        return complain("tee", "input", ENOMEM);
    for (int i = 0; i < count; i++)
        if ((fds[i] = open(argv[optind + i], O_WRONLY | O_CREAT | flags, 0666)) < 0)
            result = complain("tee", argv[optind + i], errno);
    ssize_t n;
    while ((n = read(0, buffer, sizeof(buffer))) > 0) {
        write_all(1, buffer, (size_t)n);
        for (int i = 0; i < count; i++) {
            if (fds[i] >= 0 && write_all(fds[i], buffer, (size_t)n) < 0) {
                result = complain("tee", argv[optind + i], errno);
                close(fds[i]);
                fds[i] = -1;
            }
        }
    }
    return n < 0 ? complain("tee", "input", errno) : result;
}
