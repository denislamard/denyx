// signal.h : les signaux
//
// Un signal arrête le programme qui le reçoit, sauf s'il a demandé à l'ignorer
// (SIG_IGN) ou choisi une fonction pour lui. SIGSTOP, SIGTSTP (Ctrl+Z) et SIGTTIN ne
// font que le suspendre, jusqu'à SIGCONT, et SIGCHLD ne fait rien.
//
// Une fonction appelée par un signal peut arriver au milieu de malloc ou de printf :
// le mieux est qu'elle change une variable « volatile », et que le programme la
// regarde. Pendant qu'elle tourne, le même signal attend son tour. Un read() ou un
// sleep() en cours échoue alors avec errno = EINTR.
#ifndef _SIGNAL_H
#define _SIGNAL_H

#include <sys/types.h>

// Les numéros de Linux, les mêmes que SIGNAL_... dans common/syscall.h
#define SIGHUP   1              // suspendu, et son parent est parti
#define SIGINT   2              // Ctrl+C
#define SIGQUIT  3
#define SIGILL   4              // instruction invalide
#define SIGTRAP  5
#define SIGABRT  6              // abort()
#define SIGBUS   7              // après la fin d'un fichier de mmap
#define SIGFPE   8              // division par zéro
#define SIGKILL  9              // ne peut pas être ignoré
#define SIGUSR1  10             // ces deux-là n'ont pas de sens particulier
#define SIGSEGV  11             // adresse interdite
#define SIGUSR2  12
#define SIGPIPE  13             // écrire dans un tube que personne ne lit
#define SIGALRM  14             // celui d'alarm()
#define SIGTERM  15             // « termine-toi », celui de kill par défaut
#define SIGCHLD  17             // un enfant est fini ou suspendu
#define SIGCONT  18             // reprend ; sans effet s'il n'est pas suspendu
#define SIGSTOP  19             // suspend, et ne peut pas être ignoré
#define SIGTSTP  20             // Ctrl+Z
#define SIGTTIN  21             // en arrière-plan, il veut lire le clavier
#define NSIG     32             // les numéros vont de 1 à NSIG - 1

typedef void (*sighandler_t)(int signal);
#define SIG_DFL ((sighandler_t)0)       // ce que fait le signal d'habitude
#define SIG_IGN ((sighandler_t)1)       // l'ignorer
#define SIG_ERR ((sighandler_t)-1)      // signal() a échoué

typedef unsigned sigset_t;              // un bit par signal
typedef volatile int sig_atomic_t;

// Renvoie la fonction d'avant, ou SIG_ERR
sighandler_t signal(int signal, sighandler_t handler);
int kill(pid_t pid, int signal);        // pid négatif : tout le groupe -pid
int raise(int signal);                  // à soi-même

// Garder des signaux pour plus tard (« bloqués ») : ils arrivent quand on les débloque
#define SIG_BLOCK   0                   // en bloquer d'autres
#define SIG_UNBLOCK 1                   // en débloquer
#define SIG_SETMASK 2                   // exactement ceux-là
int sigprocmask(int how, const sigset_t *set, sigset_t *old);
int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int signal);
int sigdelset(sigset_t *set, int signal);
int sigismember(const sigset_t *set, int signal);
int sigsuspend(const sigset_t *set);    // attend un signal, en ne bloquant que ceux-là

// Comme signal, à la manière de POSIX. Seul sa_handler compte : pendant la fonction, le
// même signal est toujours bloqué, et un read() interrompu échoue toujours.
struct sigaction {
    sighandler_t sa_handler;
    sigset_t sa_mask;
    int sa_flags;
};
int sigaction(int signal, const struct sigaction *action, struct sigaction *old);

#endif
