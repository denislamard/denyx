// sh : trap, des commandes à exécuter quand un signal arrive
//
// La fonction appelée par le noyau note seulement lequel est arrivé. Le shell exécute les
// commandes entre deux autres : au milieu de l'une, il pourrait tout mélanger.
#include "sh.h"

#define AT_EXIT 0                       // « trap ... EXIT » : pas un signal

static char *commands[NSIG];
static volatile unsigned arrived;        // un bit par signal

static void note_signal(int signal)
{
    arrived |= 1u << signal;
}

// Ce que fait le shell d'un signal sans commande
static void usual(int number)
{
    int keyboard = number == SIGINT || number == SIGTSTP || number == SIGTTIN;
    signal(number, interactive && keyboard ? SIG_IGN : SIG_DFL);
}

static void set_trap(int number, const char *text)
{
    free(commands[number]);
    commands[number] = text ? copy_text(text, strlen(text)) : 0;
    if (number == AT_EXIT)
        return;
    if (!text)
        usual(number);
    else if (*text)
        signal(number, note_signal);
    else
        signal(number, SIG_IGN);
}

static int run_one(int number)
{
    int code = last_code;
    char *text = copy_text(commands[number], strlen(commands[number]));    // peut changer
    run_text(text);
    free(text);
    last_code = code;
    return 128 + number;
}

int traps_run(void)
{
    int result = 0;
    for (int i = 1; arrived && i < NSIG; i++)
        if (arrived & 1u << i) {
            // Bloqué le temps d'enlever son bit : il pourrait arriver juste là
            sigset_t only, before;
            sigemptyset(&only);
            sigaddset(&only, i);
            sigprocmask(SIG_BLOCK, &only, &before);
            arrived &= ~(1u << i);
            sigprocmask(SIG_SETMASK, &before, 0);
            if (commands[i] && *commands[i])
                result = run_one(i);
        }
    return result;
}

void traps_run_exit(void)
{
    if (!commands[AT_EXIT])
        return;
    int code = last_code;
    char *text = commands[AT_EXIT];
    commands[AT_EXIT] = 0;              // une seule fois, même s'il contient exit
    interrupted = to_leave = 0;
    run_text(text);
    last_code = code;
}

void traps_forget(void)
{
    arrived = 0;
    for (int i = 0; i < NSIG; i++)
        if (commands[i] && (*commands[i] || i == AT_EXIT))     // ce qui est ignoré le reste
            set_trap(i, 0);
}

int do_trap(char **words)
{
    int result = 0;
    if (!words[1]) {
        for (int i = 0; i < NSIG; i++)
            if (commands[i])
                printf("trap -- '%s' %s\n", commands[i], i ? signal_name(i) : "EXIT");
        return 0;
    }
    if (!words[2]) {
        fprintf(stderr, "usage: trap 'COMMANDS' SIGNAL...   (- instead: the usual effect)\n"
                   "       SIGNAL: INT TERM USR1... or EXIT, the end of the shell\n");
        return 2;
    }
    const char *text = strcmp(words[1], "-") ? words[1] : 0;
    for (int i = 2; words[i]; i++) {
        int number = strcmp(words[i], "EXIT") ? signal_number(words[i]) : AT_EXIT;
        if (number < 0 || number == SIGKILL || number == SIGSTOP
            || (number && !signal_name(number))) {
            fprintf(stderr, "trap: %s: not possible with this signal\n", words[i]);
            result = 1;
        } else
            set_trap(number, text);
    }
    return result;
}
