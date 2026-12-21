// timeout : lance une commande, et l'arrête si elle dure trop longtemps
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

static volatile int rings;

static void on_alarm(int signal)
{
    (void)signal;
    rings++;
}

int main(int argc, char **argv)
{
    long seconds;
    int status;
    pid_t ended;
    if (argc < 3 || !parse_number(argv[1], &seconds) || seconds < 1 || seconds > 1000000) {
        fprintf(stderr, "usage: timeout SECONDS COMMAND [ARGUMENT...]\n");
        return 2;
    }
    signal(SIGALRM, on_alarm);
    pid_t pid = fork();
    if (pid == 0) {
        execvp(argv[2], argv + 2);
        complain("timeout", argv[2], errno);
        _exit(127);
    }
    if (pid < 0)
        return complain("timeout", argv[2], errno);
    alarm_ms(seconds * 1000);
    while ((ended = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
        kill(pid, rings == 1 ? SIGTERM : SIGKILL);
        alarm_ms(2000);                 // s'il refuse, il n'aura pas le choix
    }
    if (rings)
        return 124;                     // comme sous Linux
    return ended < 0 ? 1 : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}
