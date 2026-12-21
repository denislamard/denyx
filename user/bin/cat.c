// cat : affiche des fichiers, ou ce qu'il reçoit s'il n'en a pas
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

static int copy(int fd, const char *name)
{
    static char buffer[32768];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        if (write_all(1, buffer, (size_t)n) < 0)
            return complain("cat", "output", errno);
    return n < 0 ? complain("cat", name, errno) : 0;
}

int main(int argc, char **argv)
{
    int result = argc < 2 ? copy(0, "input") : 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            result = complain("cat", argv[i], errno);
            continue;
        }
        result |= copy(fd, argv[i]);
        close(fd);
    }
    return result;
}
