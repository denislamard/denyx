// passwd : change un mot de passe, le sien par défaut
//
// Setuid comme su : seul root peut écrire dans /etc/shadow.
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

int main(int argc, char **argv)
{
    char old[128], new[128], again[128];
    struct user u;
    protect_files();
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        fprintf(stderr, "usage: passwd [NAME]\n");
        return 2;
    }
    if (geteuid()) {
        fprintf(stderr, "passwd: my file must belong to root, with the rights 4755\n");
        return 1;
    }
    if ((argc == 2 ? find_user(argv[1], &u) : find_user_number(getuid(), &u)) < 0)
        return complain("passwd", argc == 2 ? argv[1] : "your account", errno);
    if (getuid() && getuid() != u.uid)
        return complain("passwd", u.name, EPERM);

    if (getuid()) {
        if (read_secret("current password: ", old, sizeof(old)) < 0)
            return 1;
        if (!check_password(u.name, old)) {
            sleep_ms(2000);
            fprintf(stderr, "passwd: wrong password\n");
            return 1;
        }
    }
    if (read_secret("new password: ", new, sizeof(new)) < 0)
        return 1;
    if (strlen(new) < SHORTEST_PASSWORD) {
        fprintf(stderr, "passwd: at least %d characters, nothing has changed\n", SHORTEST_PASSWORD);
        return 1;
    }
    if (read_secret("again: ", again, sizeof(again)) < 0)
        return 1;
    if (strcmp(new, again)) {
        fprintf(stderr, "passwd: they are not the same, nothing has changed\n");
        return 1;
    }
    // À partir d'ici, Ctrl+C ne doit plus arrêter le travail au milieu
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    if (set_password(u.name, new) < 0)
        return complain("passwd", u.name, errno);
    sync();
    printf("The password of %s has changed.\n", u.name);
    return 0;
}
