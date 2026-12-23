// ssh : ouvrir une session sur un autre ordinateur, par une connexion chiffrée
//   ssh utilisateur@machine              un shell, comme si on était devant
//   ssh utilisateur@machine commande     une seule commande ; son code de retour est
//                                        celui de ssh
//   -p PORT    un autre port que 22
//   -l NOM     le nom d'utilisateur, autrement que par nom@machine
//   -t  -T     demander un terminal même pour une commande (vim, top) ; ne pas en demander
//   -n         ne rien lire sur l'entrée, pour les scripts
//   -v         raconter les étapes de la connexion
// Sans nom d'utilisateur, c'est celui de la personne qui lance ssh. Le code de retour
// est 255 si ssh lui-même échoue. « ~. » en début de ligne coupe une session bloquée.
//
// Le tour du propriétaire est dans ssh.h.
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/text.h>
#include "ssh.h"

static int usage(void)
{
    fprintf(stderr, "usage: ssh [-p PORT] [-l USER] [-tTnv] [USER@]HOST [COMMAND]\n");
    return EXIT_FAILED;
}

int main(int argc, char **argv)
{
    const char *user = 0;
    long port = 22;
    int want_terminal = -1, no_input = 0, option;
    // getopt s'arrête au premier mot qui n'est pas une option : dans « ssh pc ls -l »,
    // le -l est pour ls
    while ((option = getopt(argc, argv, "p:l:tTnv")) != -1) {
        if (option == 'p') {
            if (!parse_number(optarg, &port) || port < 1 || port > 65535)
                return usage();
        } else if (option == 'l')
            user = optarg;
        else if (option == 't' || option == 'T')
            want_terminal = option == 't';
        else if (option == 'n')
            no_input = 1;
        else if (option == 'v')
            verbose = 1;
        else
            return usage();
    }
    if (optind >= argc)
        return usage();

    // nom@machine : le dernier « @ », car un nom d'utilisateur peut en contenir un
    char *host = argv[optind++], *at = strrchr(host, '@');
    if (at) {
        *at = 0;
        user = host;
        host = at + 1;
    }
    if (!user || !*user) {
        const struct passwd *me = getpwuid(getuid());
        user = me ? me->pw_name : getenv("USER");
    }
    if (!user || !*user || !*host)
        return usage();

    // La commande : les mots restants, séparés par des espaces. Le shell distant les
    // relira : c'est lui qui interprète les guillemets et les jokers.
    char *command = 0;
    if (optind < argc) {
        size_t size = 1;
        for (int i = optind; i < argc; i++)
            size += strlen(argv[i]) + 1;
        if (!(command = malloc(size)))
            fatal("out of memory");
        command[0] = 0;
        for (int i = optind; i < argc; i++) {
            strcat(command, i > optind ? " " : "");
            strcat(command, argv[i]);
        }
    }
    if (no_input) {
        int nothing = open("/dev/null", O_RDONLY);
        if (nothing < 0 || dup2(nothing, 0) < 0)
            fatal("/dev/null: %s", strerror(errno));
        close(nothing);
    }
    // Un terminal pour un shell tapé au clavier ; pas pour une commande ni un tube, dont
    // la sortie doit arriver telle quelle
    if (want_terminal < 0)
        want_terminal = !command && isatty(0);

    // Écrire sur une connexion que l'autre a fermée envoie SIGPIPE, qui arrêterait ssh
    // sans un mot : on préfère l'erreur, pour dire ce qui s'est passé
    signal(SIGPIPE, SIG_IGN);
    random_start();

    struct in_addr address;
    if (resolve(host, &address) < 0)
        fatal("%s: %s", host, strerror(errno));
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = make_address(address.s_addr, (int)port);
    if (fd < 0 || connect(fd, (struct sockaddr *)&to, sizeof(to)) < 0)
        fatal("connect to %s port %ld: %s", host, port, strerror(errno));
    debug("connected to %s port %ld", host, port);

    transport_start(fd, host, (int)port);
    authenticate(user, host);
    int code = session_run(fd, command, want_terminal);
    transport_stop("disconnected by user");
    close(fd);
    free(command);
    if (want_terminal)
        fprintf(stderr, "Connection to %s closed.\n", host);
    return code;
}
