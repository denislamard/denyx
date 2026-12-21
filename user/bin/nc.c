// nc : brancher le clavier (ou un tube) sur une connexion réseau
//   nc HOST PORT          se connecter, en TCP
//   nc -l PORT            attendre une connexion, puis faire de même
//   nc -u HOST PORT       des messages UDP : une ligne lue = un message
//   nc -u -l PORT         recevoir des messages UDP, et les afficher
//   -w SECONDS            abandonner si rien n'arrive pendant ce temps
//
// Ce qu'on lit sur l'entrée part sur le réseau, et ce qui arrive est écrit sur la
// sortie. Deux choses à faire en même temps : nc se dédouble. L'enfant lit l'entrée,
// le parent lit le réseau. À la fin de l'entrée, l'enfant le dit à l'autre côté
// (shutdown) ; quand l'autre côté a fini, le parent arrête l'enfant.
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/system.h>
#include <denyx/text.h>

static int usage(void)
{
    fprintf(stderr, "usage: nc [-u] [-w SECONDS] HOST PORT    or    nc [-u] -l PORT\n");
    return 2;
}

static int parse_port(const char *text)
{
    long port;
    return parse_number(text, &port) && port > 0 && port < 65536 ? (int)port : -1;
}

// L'entrée vers la socket, jusqu'à sa fin
static void send_input(int fd, int udp, const struct sockaddr_in *to)
{
    char buffer[4096];
    ssize_t n;
    while ((n = read(0, buffer, sizeof(buffer))) > 0)
        if ((udp ? sendto(fd, buffer, (size_t)n, 0, (const struct sockaddr *)to, sizeof(*to))
                 : write_all(fd, buffer, (size_t)n)) < 0)
            break;
    if (!udp)
        shutdown(fd, SHUT_WR);
}

int main(int argc, char **argv)
{
    int listening = 0, udp = 0, option;
    long wait_s = 0;
    while ((option = getopt(argc, argv, "luw:")) != -1) {
        if (option == 'l')
            listening = 1;
        else if (option == 'u')
            udp = 1;
        else if (option != 'w' || !parse_number(optarg, &wait_s) || wait_s < 1)
            return usage();
    }
    int words = argc - optind;
    if (words != (listening ? 1 : 2))
        return usage();
    int port = parse_port(argv[argc - 1]);
    if (port < 0)
        return usage();

    int fd = socket(AF_INET, udp ? SOCK_DGRAM : SOCK_STREAM, 0);
    if (fd < 0)
        return complain("nc", "socket", errno);
    struct sockaddr_in peer;
    int failed = 0;
    if (listening) {
        struct sockaddr_in local = make_address(INADDR_ANY, port);
        failed = bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0;
        if (!failed && !udp) {
            failed = listen(fd, 1) < 0;
            if (!failed && wait_s)
                set_timeout(fd, wait_s * 1000);
            socklen_t length = sizeof(peer);
            int connection = failed ? -1 : accept(fd, (struct sockaddr *)&peer, &length);
            int error = errno;
            close(fd);
            errno = error;
            fd = connection;
            failed = fd < 0;
        }
    } else {
        struct in_addr address;
        if (resolve(argv[optind], &address) < 0)
            return complain("nc", argv[optind], errno);
        peer = make_address(address.s_addr, port);
        failed = connect(fd, (struct sockaddr *)&peer, sizeof(peer)) < 0;
    }
    if (failed)
        return complain("nc", argv[argc - 1], errno);
    if (wait_s)
        set_timeout(fd, wait_s * 1000);

    // Un serveur UDP ne sait pas à qui répondre : il ne fait que recevoir
    pid_t child = listening && udp ? 0 : fork();
    if (child == 0 && !(listening && udp)) {
        send_input(fd, udp, &peer);
        exit(0);
    }
    char buffer[4096];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        if (write_all(1, buffer, (size_t)n) < 0)
            break;
    if (n < 0 && errno != EINTR)
        complain("nc", "receive", errno);
    if (child > 0) {
        kill(child, SIGTERM);
        waitpid(child, 0, 0);
    }
    close(fd);
    return n < 0;
}
