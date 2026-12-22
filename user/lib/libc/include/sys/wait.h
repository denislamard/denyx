// sys/wait.h : attendre la fin d'un enfant
#ifndef _SYS_WAIT_H
#define _SYS_WAIT_H

#include <sys/types.h>

#define WNOHANG   1             // ne pas attendre : 0 si aucun n'est fini
#define WUNTRACED 2             // signaler aussi ceux qui sont suspendus (Ctrl+Z)

// Ce que contient `status`
#define WIFEXITED(s)   (((s) & 0x7F) == 0)                  // fini de lui-même
#define WEXITSTATUS(s) (((s) >> 8) & 0xFF)                  // ... avec ce résultat
#define WIFSIGNALED(s) (((s) & 0x7F) != 0 && ((s) & 0x7F) != 0x7F)  // arrêté par un signal
#define WTERMSIG(s)    ((s) & 0x7F)                         // ... celui-là
#define WIFSTOPPED(s)  (((s) & 0xFF) == 0x7F)               // seulement suspendu
#define WSTOPSIG(s)    WEXITSTATUS(s)

pid_t wait(int *status);                                // n'importe quel enfant
pid_t waitpid(pid_t pid, int *status, int options);     // pid -1 : n'importe lequel

#endif
