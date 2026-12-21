// login : demande qui est là, puis devient cet utilisateur et lance son shell
//
// init le lance sur chaque console, au nom de root. Il disparaît en devenant le shell :
// quand celui-ci se termine, init en lance un nouveau.
#include "login.h"

// « make run LOGIN=root » : sans rien demander. Sur un vrai PC, il n'y a rien à lire.
static int automatic(struct user *u)
{
    char text[64];
    int fd = open("/proc/cmdline", O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, text, sizeof(text) - 1);
    if (fd >= 0)
        close(fd);
    text[n > 0 ? n : 0] = 0;
    char *end = strchr(text, '\n');
    if (end)
        *end = 0;
    return strncmp(text, "login=", 6) == 0 && find_user(text + 6, u) == 0;
}

int read_answer(const char *question, char *answer, size_t size)
{
    printf("%s", question);
    ssize_t n = read(0, answer, size - 1);
    if (n < 0) {
        sleep_ms(1000);                 // plus de clavier ?
        exit(1);
    }
    answer[n] = 0;
    char *end = strchr(answer, '\n');
    if (!end) {                         // trop long : oublier le reste de la ligne
        while (n > 0 && !strchr(answer, '\n')) {
            n = read(0, answer, size - 1);
            answer[n > 0 ? n : 0] = 0;
        }
        return 0;
    }
    *end = 0;
    return answer[0] != 0;
}

// Renvoie 0 si ce n'est pas la bonne personne
static int ask(struct user *u)
{
    char name[USER_NAME_SIZE + 1], password[128];
    if (!read_answer("login: ", name, sizeof(name))
        || read_secret("password: ", password, sizeof(password)) < 0)
        return 0;
    int good = check_password(name, password) && find_user(name, u) == 0;
    memset(password, 0, sizeof(password));
    if (!good) {
        sleep_ms(2000);                 // essayer tous les mots de passe serait long
        printf("Wrong name or password.\n");
    }
    return good;
}

static void show(const char *path)
{
    char text[1024];
    int fd = open(path, O_RDONLY);
    ssize_t n;
    while (fd >= 0 && (n = read(fd, text, sizeof(text))) > 0)
        write_all(1, text, (size_t)n);
    if (fd >= 0)
        close(fd);
}

int main(void)
{
    struct user u;
    char console[32], name[64];
    if (geteuid()) {
        fprintf(stderr, "login: only init can start me (try su)\n");
        return 1;
    }
    // Ctrl+C ne doit pas nous arrêter : init finirait par renoncer
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    // La console revient à root, sans aucun programme de l'utilisateur précédent
    snprintf(console, sizeof(console), "/dev/console%d", use_console(0));
    hang_up();
    chown(console, 0, 0);
    tcsetpgrp(0, getpid());

    int known = automatic(&u);
    if (!known && is_first_start()) {
        if (use_console(0) == 1)
            known = set_up(&u) == 0;
        else {                          // une seule fois pour toutes les consoles
            printf("\nThis is the first start of denyx: see console 1 (Alt+F1).\n");
            while (is_first_start())
                sleep_ms(500);
        }
    }
    if (!known) {
        printf("\ndenyx, console %d\n\n", use_console(0));
        while (!ask(&u))
            ;
    }
    chown(console, u.uid, u.gid);
    if (become_user(&u) < 0)
        return complain("login", u.name, errno);
    if (chdir(u.home) < 0) {
        complain("login", u.home, errno);
        chdir("/");
    }
    welcome(&u);
    show("/etc/motd");                  // le message de l'administrateur, s'il y en a un
    signal(SIGINT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    snprintf(name, sizeof(name), "%s", base_name(u.shell));
    execv(u.shell, (char *[]){ name, 0 });
    return complain("login", u.shell, errno);
}
