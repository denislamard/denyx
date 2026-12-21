// monitor : note la mémoire libre à intervalles réguliers. C'est le service
// d'exemple de /etc/init.conf ; on lit ses notes avec « cat /run/log/monitor ».
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

// Copie la première ligne d'un fichier dans text
static void first_line(const char *path, char *text, size_t size)
{
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, text, size - 1);
    text[n > 0 ? n : 0] = 0;
    *strchr(text, strchr(text, '\n') ? '\n' : 0) = 0;
    if (fd >= 0)
        close(fd);
}

int main(int argc, char **argv)
{
    char uptime[64], memory[64];
    long seconds;
    if (argc != 2 || !parse_number(argv[1], &seconds) || seconds < 1 || seconds > 1000000) {
        fprintf(stderr, "usage: monitor SECONDS\n");
        return 2;
    }
    for (;;) {
        first_line("/proc/uptime", uptime, sizeof(uptime));
        first_line("/proc/meminfo", memory, sizeof(memory));
        printf("%s s  %s\n", uptime, memory);
        sleep_ms(seconds * 1000);
    }
}
