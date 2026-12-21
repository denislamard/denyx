// wc : compte les lignes, les mots et les octets
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <denyx/text.h>

static int count(int fd, const char *name)
{
    static char buffer[32768];
    unsigned long lines = 0, words = 0, bytes = 0;
    int in_word = 0;
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
        bytes += (unsigned long)n;
        for (long i = 0; i < n; i++) {
            int blank = buffer[i] == ' ' || buffer[i] == '\n' || buffer[i] == '\t';
            lines += buffer[i] == '\n';
            words += !blank && !in_word;
            in_word = !blank;
        }
    }
    if (n < 0)
        return complain("wc", name, errno);
    printf("%7lu %7lu %7lu %s\n", lines, words, bytes, name);
    return 0;
}

int main(int argc, char **argv)
{
    int result = argc < 2 ? count(0, "") : 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            result = complain("wc", argv[i], errno);
            continue;
        }
        result |= count(fd, argv[i]);
        close(fd);
    }
    return result;
}
