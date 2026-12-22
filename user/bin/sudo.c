// sudo : lance une commande au nom de root, en donnant son propre mot de passe
//   sudo chmod 755 /home/hello
//   sudo -u anne id            au nom d'anne plutôt que de root
//   echo 1234 | sudo -S id     le mot de passe vient de l'entrée, pas du clavier
//
// La différence avec su : su demande le mot de passe de root, à n'importe qui. sudo
// demande à l'utilisateur le sien, et ne sert que les membres du groupe admin
// (/etc/group). On donne ainsi les droits de root à quelqu'un sans lui confier le mot
// de passe de root, et on les lui reprend en le retirant du groupe.
//
// Ce fichier est « setuid », comme su : il appartient à root, et le noyau le lance au
// nom de root quel que soit celui qui le demande. Il est donc seul responsable de la
// vérification, et tout ce qu'il reçoit (arguments, variables, fichiers ouverts) est
// choisi par quelqu'un qui n'a peut-être aucun droit. D'où l'ordre :
//   1. qui demande ? Le noyau le sait (getuid) : on ne croit pas $USER
//   2. est-il du groupe admin ? Sinon, on s'arrête avant toute question
//   3. son mot de passe, trois essais
//   4. un environnement neuf, et les fichiers en trop fermés
//   5. devenir root pour de bon, puis laisser la place à la commande
// Au moindre doute (un fichier illisible, plus de mémoire...), on refuse.
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

#define GROUP  "admin"                  // ceux qui ont droit à sudo
#define FOLDER "/bin"                   // où est une commande donnée sans « / »
#define TRIES  3

// Le mot de passe se tape au clavier, même quand l'entrée ou la sortie sont ailleurs :
// dans « echo x | sudo tee f », le tube est pour tee, et dans « sudo ls | wc », la
// question ne doit pas partir chez wc. read_secret parle par les fichiers 0 et 1 : on
// y met la console le temps de la question, puis on remet ceux d'avant.
// Renvoie 0, ou -1 avec la raison dans errno (EINTR : Ctrl+C).
static int ask_on_console(const char *question, char *answer, size_t size)
{
    int console = open("/dev/console", O_RDWR), input = dup(0), output = dup(1);
    int result = -1, error = errno;
    if (console >= 0 && input >= 0 && output >= 0) {
        fflush(stdout);
        if (dup2(console, 0) == 0 && dup2(console, 1) == 1)
            result = read_secret(question, answer, size);
        error = errno;
        fflush(stdout);
        // Sans eux, la commande lirait et écrirait au mauvais endroit
        if (dup2(input, 0) < 0 || dup2(output, 1) < 0) {
            result = -1;
            error = errno;
        }
    }
    close(console);
    close(input);
    close(output);
    errno = error;
    return result;
}

// 1 si c'est le bon. Rien n'est affiché sur la sortie, qui appartient à la commande.
static int prove(const struct user *me, int from_input)
{
    char question[USER_NAME_SIZE + 32], password[128];
    snprintf(question, sizeof(question), "[sudo] password for %s: ", me->name);
    // -S : un seul essai, car personne n'est là pour se corriger
    for (int i = 0; i < (from_input ? 1 : TRIES); i++) {
        if ((from_input ? read_secret("", password, sizeof(password))
                        : ask_on_console(question, password, sizeof(password))) < 0) {
            if (errno != EINTR)
                complain("sudo", "cannot ask the password", errno);
            return 0;
        }
        int good = check_password(me->name, password);
        memset(password, 0, sizeof(password));
        if (good)
            return 1;
        sleep_ms(2000);                 // pour qui les essaierait tous
        fprintf(stderr, "sudo: wrong password\n");
    }
    return 0;
}

// « CET-1CEST » ou « CET-1CEST,M3.5.0,M10.5.0/3 » : court, et rien d'étrange
static int is_time_zone(const char *s)
{
    size_t n = 0;
    for (; s[n]; n++)
        if (!isalnum((unsigned char)s[n]) && !strchr("+-,./:", s[n]))
            return 0;
    return n > 0 && n < 64;
}

static char *variable(const char *name, const char *value)
{
    size_t size = strlen(name) + strlen(value) + 2;
    char *text = malloc(size);
    if (!text)
        exit(complain("sudo", name, ENOMEM));
    snprintf(text, size, "%s=%s", name, value);
    return text;
}

// Les variables de l'appelant peuvent contenir n'importe quoi, et la commande leur
// ferait confiance au nom de root. Elle en reçoit donc de nouvelles, écrites ici. On ne
// garde que le fuseau horaire, s'il en a bien l'air. SUDO_USER dit qui a demandé.
static char **new_environment(const struct user *me, const struct user *target)
{
    static char *list[10];
    char number[16];
    const char *zone = getenv("TZ");
    int n = 0;
    list[n++] = variable("PATH", FOLDER);
    list[n++] = variable("HOME", target->home);
    list[n++] = variable("USER", target->name);
    list[n++] = variable("SHELL", target->shell);
    if (zone && is_time_zone(zone))
        list[n++] = variable("TZ", zone);
    list[n++] = variable("SUDO_USER", me->name);
    snprintf(number, sizeof(number), "%u", me->uid);
    list[n++] = variable("SUDO_UID", number);
    snprintf(number, sizeof(number), "%u", me->gid);
    list[n++] = variable("SUDO_GID", number);
    list[n] = 0;
    return list;
}

// Un script est du texte : aucun octet nul au début (comme le shell, sh/run.c)
static int is_script(const char *path)
{
    char start[128];
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, start, sizeof(start));
    if (fd >= 0)
        close(fd);
    for (ssize_t i = 0; i < n; i++)
        if (!start[i])
            return 0;
    return n > 0;
}

int main(int argc, char **argv)
{
    const char *name = "root";
    struct user me, target;
    char path[PATH_MAX];
    int i = 1, from_input = 0;
    protect_files();
    // Nos options s'arrêtent au premier mot qui n'en est pas une : dans « sudo ls -l »,
    // -l est pour ls
    for (; i < argc && argv[i][0] == '-'; i++)
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (strcmp(argv[i], "-S") == 0)
            from_input = 1;
        else if (strcmp(argv[i], "-u") == 0 && i + 1 < argc)
            name = argv[++i];
        else
            i = argc;
    if (i >= argc || !argv[i][0]) {
        fprintf(stderr, "usage: sudo [-u NAME] [-S] COMMAND [ARGUMENT...]\n"
                        "       -u: as this user, not root   -S: the password comes from the input\n");
        return 2;
    }
    char *command = argv[i];
    if (geteuid()) {
        fprintf(stderr, "sudo: my file must belong to root, with the rights 4755\n");
        return 1;
    }

    if (find_user_number(getuid(), &me) < 0)
        return complain("sudo", "your account", errno);
    if (find_user(name, &target) < 0) {
        fprintf(stderr, "sudo: %s: no such user\n", name);
        return 1;
    }
    if (getuid()) {                     // root n'a rien à prouver
        if (!user_in_group(me.uid, GROUP)) {
            fprintf(stderr, "sudo: %s is not in the group %s: not permitted\n", me.name, GROUP);
            return 1;
        }
        if (!prove(&me, from_input))
            return 1;
    }

    char **environment = new_environment(&me, &target);
    // Un fichier resté ouvert chez l'appelant le serait aussi chez la commande, qui
    // n'en sait rien. Le noyau en permet 32 par programme.
    for (int fd = 3; fd < 256; fd++)
        close(fd);
    // Pour de bon : après cela, plus rien ne nous relie à l'appelant, et on ne peut
    // plus revenir en arrière
    if (become_user(&target) < 0)
        return complain("sudo", target.name, errno);

    // Sans « / », la commande est celle de /bin, jamais celle du dossier courant ni d'un
    // $PATH choisi par l'appelant
    int length = strchr(command, '/') ? snprintf(path, sizeof(path), "%s", command)
                                      : snprintf(path, sizeof(path), FOLDER "/%s", command);
    if (length >= (int)sizeof(path))
        return complain("sudo", command, ENAMETOOLONG);
    execve(path, argv + i, environment);
    if (errno == ENOEXEC && is_script(path)) {
        // C'est le shell qui lit un script : « sh chemin arguments ». Le mot d'avant
        // la commande, qui ne sert plus, lui donne son nom.
        argv[i - 1] = "sh";
        argv[i] = path;
        execve("/bin/sh", argv + i - 1, environment);
    }
    int error = errno;
    complain("sudo", command, error);
    return error == ENOENT ? 127 : 126;
}
