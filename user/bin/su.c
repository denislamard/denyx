// su : devient un autre utilisateur, root par défaut, en donnant son mot de passe
//   su               un shell au nom de root, jusqu'à exit
//   su anne -c id    une seule commande
//
// Ce fichier est « setuid » : il appartient à root, et le noyau le lance au nom de root
// quel que soit celui qui le demande. Il est donc seul responsable de la vérification.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

int main(int argc, char **argv)
{
    const char *name = "root", *command = 0;
    char password[128];
    struct user u;
    int named = 0;
    protect_files();
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc && !command)
            command = argv[++i];
        else if (argv[i][0] != '-' && !named++)
            name = argv[i];
        else {
            fprintf(stderr, "usage: su [NAME] [-c COMMAND]\n");
            return 2;
        }
    if (geteuid()) {
        fprintf(stderr, "su: my file must belong to root, with the rights 4755\n");
        return 1;
    }
    if (getuid()) {
        if (read_secret("password: ", password, sizeof(password)) < 0)
            return 1;
        int good = check_password(name, password);
        memset(password, 0, sizeof(password));
        if (!good) {
            sleep_ms(2000);
            fprintf(stderr, "su: wrong name or password\n");
            return 1;
        }
    }
    if (find_user(name, &u) < 0 || become_user(&u) < 0)
        return complain("su", name, errno);
    char *words[] = { "sh", command ? "-c" : 0, (char *)command, 0 };
    execv(u.shell, words);
    return complain("su", u.shell, errno);
}
