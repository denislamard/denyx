// kill : envoie un signal à des processus. Sans préciser, TERM, qui les arrête.
//   kill -9 12   même s'ils ignorent les signaux        kill -l   la liste
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    long pid;
    int number = SIGTERM, first = 1, result = 0;
    if (argc > 1 && strcmp(argv[1], "-l") == 0) {
        for (int i = 1; i < NSIG; i++)
            if (signal_name(i))
                printf("%2d %s\n", i, signal_name(i));
        return 0;
    }
    if (argc > 1 && argv[1][0] == '-') {
        if ((number = signal_number(argv[1] + 1)) < 0)
            argc = 0;
        first = 2;
    }
    if (argc <= first) {
        fprintf(stderr, "usage: kill [-SIGNAL] PID...   or   kill -l\n");
        return 2;
    }
    for (int i = first; i < argc; i++) {
        if (!parse_number(argv[i], &pid))
            result = complain("kill", argv[i], EINVAL);
        else if (kill((pid_t)pid, number) < 0)
            result = complain("kill", argv[i], errno);
    }
    return result;
}
