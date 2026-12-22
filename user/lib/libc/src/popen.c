// libc/src/popen.c : lancer une commande et lire ce qu'elle écrit (ou lui écrire)
//
//   FILE *f = popen("ls /bin", "r");
//   while (fgets(line, sizeof(line), f)) ...
//   pclose(f);
// Un tube relie les deux : un côté devient le FILE rendu, l'autre l'entrée ou la sortie
// standard de « /bin/sh -c commande ».
#include "libc.h"
#include <sys/wait.h>

// Les commandes en cours : pclose doit savoir qui attendre
struct command {
    FILE *f;
    pid_t pid;
    struct command *next;
};
static struct command *running;

FILE *popen(const char *command, const char *mode)
{
    int reading = mode[0] == 'r';
    if ((mode[0] != 'r' && mode[0] != 'w') || (mode[1] && mode[1] != 'e')) {
        errno = EINVAL;
        return 0;
    }
    struct command *c = malloc(sizeof(*c));
    int ends[2];                        // ends[0] pour lire, ends[1] pour écrire
    if (!c || pipe(ends) < 0) {
        free(c);
        return 0;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(ends[0]);
        close(ends[1]);
        free(c);
        return 0;
    }
    if (pid == 0) {
        // L'enfant : son côté du tube devient sa sortie (ou son entrée). Il ferme ceux des
        // autres commandes, sinon elles ne verraient jamais la fin de leur tube.
        for (struct command *other = running; other; other = other->next)
            close(fileno(other->f));
        int mine = ends[reading ? 1 : 0], target = reading ? 1 : 0;
        dup2(mine, target);
        for (int i = 0; i < 2; i++)
            if (ends[i] != target)
                close(ends[i]);
        execl("/bin/sh", "sh", "-c", command, (char *)0);
        _exit(127);
    }
    close(ends[reading ? 1 : 0]);
    c->f = fdopen(ends[reading ? 0 : 1], reading ? "r" : "w");
    if (!c->f) {
        close(ends[reading ? 0 : 1]);
        waitpid(pid, 0, 0);
        free(c);
        return 0;
    }
    c->pid = pid;
    c->next = running;
    running = c;
    return c->f;
}

int pclose(FILE *f)
{
    struct command **at = &running;
    while (*at && (*at)->f != f)
        at = &(*at)->next;
    if (!*at) {
        errno = ECHILD;
        return -1;
    }
    struct command *c = *at;
    *at = c->next;
    fclose(f);                          // la commande voit la fin de son entrée
    int status;
    pid_t pid;
    while ((pid = waitpid(c->pid, &status, 0)) < 0 && errno == EINTR)
        ;
    free(c);
    return pid < 0 ? -1 : status;
}
