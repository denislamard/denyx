// service : montre les services, en arrête ou en relance un
//
// C'est init qui fait le travail : voir ask_init dans la libc.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

static char text[16384];

static int read_list(void)
{
    int fd = open("/run/services", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof(text) - 1);
    if (fd >= 0)
        close(fd);
    text[n > 0 ? n : 0] = 0;
    return n < 0 ? -1 : 0;
}

// La ligne de ce service dans la liste, ou 0
static const char *find(const char *name)
{
    size_t n = strlen(name);
    for (const char *line = strchr(text, '\n'); line && *++line; line = strchr(line, '\n'))
        if (memcmp(line, name, n) == 0 && line[n] == ' ')
            return line;
    return 0;
}

int main(int argc, char **argv)
{
    if (read_list() < 0) {
        fprintf(stderr, "service: init is not running\n");
        return 1;
    }
    if (argc == 1) {
        write_all(1, text, strlen(text));
        return 0;
    }
    if (argc != 3 || (strcmp(argv[1], "start") && strcmp(argv[1], "stop")
                      && strcmp(argv[1], "restart"))) {
        fprintf(stderr, "usage: service [start|stop|restart NAME]\n");
        return 2;
    }
    if (!find(argv[2])) {
        fprintf(stderr, "service: %s: no such service\n", argv[2]);
        return 1;
    }

    int refused = ask_init(argv[1], argv[2]) < 0;
    if (refused && errno == EPERM)
        return complain("service", "only root and the group admin can", errno);
    if (refused) {
        fprintf(stderr, "service: init does not answer\n");
        return 1;
    }
    // Attendre que le service soit vraiment arrêté
    for (int i = 0; i < 60; i++) {
        sleep_ms(50);
        if (read_list())
            return 0;                   // init s'est arrêté avec sa console
        const char *line = find(argv[2]);
        if (!line || memcmp(line + 21, "stopping", 8) == 0)
            continue;
        const char *end = strchr(line, '\n');
        write_all(1, line, end ? (size_t)(end - line) + 1 : strlen(line));
        return 0;
    }
    fprintf(stderr, "service: %s does not stop\n", argv[2]);
    return 1;
}
