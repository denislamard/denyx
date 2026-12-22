// libc/src/signal.c : les signaux
//
// Le noyau appelle la fonction choisie, puis elle revient à signal_return
// (syscall.asm), qui lui rend la main. La libc retient la fonction de chaque signal,
// pour que signal() puisse rendre la précédente.
#include "libc.h"
#include <signal.h>

void signal_return(void);                       // syscall.asm
_Static_assert(SYS_SIGNAL_RETURN == 1014, "syscall.asm has another number");
_Static_assert(SIGINT == SIGNAL_INTERRUPT && SIGTSTP == SIGNAL_STOP_KEY && NSIG == SIGNAL_COUNT,
               "signal.h and syscall.h differ");

static sighandler_t handlers[NSIG];

sighandler_t signal(int number, sighandler_t handler)
{
    if (number <= 0 || number >= NSIG) {
        errno = EINVAL;
        return SIG_ERR;
    }
    long result = handler == SIG_DFL || handler == SIG_IGN
                ? syscall(SYS_SIGNAL, number, (long)handler, 0)
                : syscall(SYS_SIGNAL, number, (long)handler, (long)signal_return);
    if (libc_result(result) < 0)
        return SIG_ERR;
    sighandler_t old = handlers[number];
    handlers[number] = handler;
    return old;
}

int sigaction(int number, const struct sigaction *action, struct sigaction *old)
{
    if (number <= 0 || number >= NSIG)
        return (int)libc_fail(EINVAL);
    if (old)
        *old = (struct sigaction){ .sa_handler = handlers[number] };
    return action && signal(number, action->sa_handler) == SIG_ERR ? -1 : 0;
}

int kill(pid_t pid, int number) { return (int)libc_result(syscall(SYS_KILL, pid, number, 0)); }
int raise(int number) { return kill(getpid(), number); }

int sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
    sigset_t now = (sigset_t)syscall(SYS_SIGNAL_BLOCK, 0, 0, 0);
    if (old)
        *old = now;
    if (!set)
        return 0;
    sigset_t wanted = how == SIG_BLOCK ? now | *set : how == SIG_UNBLOCK ? now & ~*set
                    : how == SIG_SETMASK ? *set : 0;
    if (how < SIG_BLOCK || how > SIG_SETMASK)
        return (int)libc_fail(EINVAL);
    syscall(SYS_SIGNAL_BLOCK, wanted, 1, 0);
    return 0;
}

int sigsuspend(const sigset_t *set)
{
    libc_flush_before_waiting();
    return (int)libc_result(syscall(SYS_SIGNAL_WAIT, *set, 0, 0));
}

int pause(void)
{
    sigset_t now;
    sigprocmask(SIG_BLOCK, 0, &now);
    return sigsuspend(&now);
}

static int valid(int number) { return number > 0 && number < NSIG; }
int sigemptyset(sigset_t *set) { *set = 0; return 0; }
int sigfillset(sigset_t *set) { *set = ~1u; return 0; }

int sigaddset(sigset_t *set, int number)
{
    if (!valid(number))
        return (int)libc_fail(EINVAL);
    *set |= 1u << number;
    return 0;
}

int sigdelset(sigset_t *set, int number)
{
    if (!valid(number))
        return (int)libc_fail(EINVAL);
    *set &= ~(1u << number);
    return 0;
}

int sigismember(const sigset_t *set, int number)
{
    return valid(number) ? (int)(*set >> number & 1) : (int)libc_fail(EINVAL);
}

// ── Les noms : pour kill, trap et strsignal ──
static const struct {
    int number;
    const char *name, *text;
} signals[] = {
    { SIGHUP, "HUP", "hangup" }, { SIGINT, "INT", "interrupted" }, { SIGQUIT, "QUIT", "quit" },
    { SIGILL, "ILL", "illegal instruction" }, { SIGTRAP, "TRAP", "trap" },
    { SIGABRT, "ABRT", "aborted" }, { SIGBUS, "BUS", "bus error" },
    { SIGFPE, "FPE", "division by zero" }, { SIGKILL, "KILL", "killed" },
    { SIGUSR1, "USR1", "user signal 1" }, { SIGSEGV, "SEGV", "segmentation fault" },
    { SIGUSR2, "USR2", "user signal 2" }, { SIGPIPE, "PIPE", "broken pipe" },
    { SIGALRM, "ALRM", "alarm clock" }, { SIGTERM, "TERM", "terminated" },
    { SIGCHLD, "CHLD", "child finished" }, { SIGCONT, "CONT", "continued" },
    { SIGSTOP, "STOP", "stopped" }, { SIGTSTP, "TSTP", "stopped" },
    { SIGTTIN, "TTIN", "stopped (tty input)" },
};
#define COUNT (int)(sizeof(signals) / sizeof(signals[0]))

const char *signal_name(int number)
{
    for (int i = 0; i < COUNT; i++)
        if (signals[i].number == number)
            return signals[i].name;
    return 0;
}

char *strsignal(int number)
{
    for (int i = 0; i < COUNT; i++)
        if (signals[i].number == number)
            return (char *)signals[i].text;
    return "unknown signal";
}

int signal_number(const char *text)
{
    long number;
    if (parse_number(text, &number))
        return number >= 0 && number < NSIG ? (int)number : -1;
    if (strncmp(text, "SIG", 3) == 0)
        text += 3;
    for (int i = 0; i < COUNT; i++)
        if (strcmp(signals[i].name, text) == 0)
            return signals[i].number;
    return -1;
}
