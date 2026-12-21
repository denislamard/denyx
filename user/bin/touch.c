// touch : crée des fichiers vides, ou met leur date à maintenant
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <utime.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int result = 0;
    if (argc < 2) {
        fprintf(stderr, "usage: touch FILE...\n");
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        int ok = utime(argv[i], 0) == 0;          // 0 : maintenant
        if (!ok && errno == ENOENT) {
            int fd = open(argv[i], O_WRONLY | O_CREAT, 0666);
            ok = fd >= 0 && close(fd) == 0;
        }
        if (!ok)
            result = complain("touch", argv[i], errno);
    }
    return result;
}
