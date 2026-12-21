// nettest : éprouve le réseau (make test-network)
//
// Sur la boucle locale (127.0.0.1), puis vers QEMU : 10.0.2.2 est le PC qui fait
// tourner QEMU, et 10.0.2.100:80 un petit serveur (qemu/net_server.py).
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/network.h>
#include <denyx/system.h>
#include <denyx/text.h>

#define CHECK(ok) do { if (!(ok)) fail(__LINE__, #ok); } while (0)
#define FAILS_WITH(call, code) ((call) < 0 && errno == (code))     // échoue, pour cette raison
#define SERVER "10.0.2.100"

static void fail(int line, const char *what)
{
    printf("network test FAILED, line %d: %s\n", line, what);
    exit(1);
}

static in_addr_t ip(const char *text)
{
    struct in_addr a = { 0 };
    CHECK(inet_aton(text, &a));
    return a.s_addr;
}

// Les appels des sockets, avec une struct sockaddr_in : sa taille va de soi
static int bind_to(int fd, const struct sockaddr_in *a)
{
    return bind(fd, (const struct sockaddr *)a, sizeof(*a));
}

static int connect_to(int fd, const struct sockaddr_in *a)
{
    return connect(fd, (const struct sockaddr *)a, sizeof(*a));
}

static int accept_from(int fd, struct sockaddr_in *from)
{
    socklen_t length = sizeof(*from);
    return accept(fd, (struct sockaddr *)from, &length);
}

static ssize_t send_to(int fd, const void *data, size_t size, const struct sockaddr_in *to)
{
    return sendto(fd, data, size, 0, (const struct sockaddr *)to, sizeof(*to));
}

static ssize_t receive_from(int fd, void *data, size_t size, struct sockaddr_in *from)
{
    socklen_t length = sizeof(*from);
    return recvfrom(fd, data, size, 0, (struct sockaddr *)from, &length);
}

static int socket_name(int fd, struct sockaddr_in *a)
{
    socklen_t length = sizeof(*a);
    return getsockname(fd, (struct sockaddr *)a, &length);
}

static int peer_name(int fd, struct sockaddr_in *a)
{
    socklen_t length = sizeof(*a);
    return getpeername(fd, (struct sockaddr *)a, &length);
}

static uint8_t pattern(long i)
{
    return (uint8_t)(i % 251);
}

static int wait_child(pid_t pid)
{
    int status = -1;
    CHECK(waitpid(pid, &status, 0) == pid);
    return status;
}

// ── Les cartes ──
static void test_interfaces(void)
{
    struct interface_info info;
    CHECK(network(NETWORK_GET, 0, &info) == 1 && !strcmp(info.name, "lo"));
    CHECK(info.address == ip("127.0.0.1"));
    // eth0 : l'adresse de DHCP arrive peut-être encore
    int found = 0;
    for (int tries = 0; tries < 50 && !found; tries++) {
        CHECK(network(NETWORK_GET, 1, &info) == 1 && !strcmp(info.name, "eth0"));
        found = info.address != 0;
        if (!found)
            sleep_ms(100);
    }
    CHECK(found && info.address == ip("10.0.2.15") && info.netmask == ip("255.255.255.0"));
    CHECK(info.gateway == ip("10.0.2.2") && info.dns == ip("10.0.2.3") && info.link && info.dhcp);
    CHECK(network(NETWORK_GET, 2, &info) == 0);
    CHECK(network(NETWORK_GET, -1, &info) == 0);
    CHECK(FAILS_WITH(network(7, 0, &info), EINVAL));
    memcpy(info.name, "nothing", 8);
    CHECK(FAILS_WITH(network(NETWORK_SET, 0, &info), ENODEV));
}

// ── Les adresses ──
static void test_addresses(void)
{
    struct in_addr a = { ip("192.168.1.254") };
    char text[INET_ADDRSTRLEN];
    CHECK(!strcmp(inet_ntoa(a), "192.168.1.254"));
    CHECK(inet_ntop(AF_INET, &a, text, sizeof(text)) && !strcmp(text, "192.168.1.254"));
    CHECK(!inet_ntop(AF_INET, &a, text, 8) && inet_addr("1.2.3.4") == ip("1.2.3.4"));
    CHECK(!inet_aton("1.2.3", &a) && !inet_aton("1.2.3.256", &a) && !inet_aton("1.2.3.4.", &a));
    CHECK(!inet_aton("a.b.c.d", &a) && !inet_aton("", &a) && inet_addr("x") == INADDR_NONE);
    CHECK(htons(0x1234) == 0x3412 && htonl(0x01020304) == 0x04030201);
    CHECK(resolve("localhost", &a) == 0 && a.s_addr == ip("127.0.0.1"));
    CHECK(resolve("denyx", &a) == 0 && a.s_addr == ip("127.0.0.1"));      // dans /etc/hosts
    CHECK(resolve("10.1.2.3", &a) == 0 && a.s_addr == ip("10.1.2.3"));
    CHECK(FAILS_WITH(resolve("no-such-name.invalid", &a), EUNKNOWNHOST)
          || FAILS_WITH(resolve("no-such-name.invalid", &a), ETIMEDOUT));
    // À la manière standard
    struct hostent *h = gethostbyname("denyx");
    CHECK(h && h->h_length == 4 && ((struct in_addr *)h->h_addr)->s_addr == ip("127.0.0.1"));
    struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *found;
    CHECK(getaddrinfo("localhost", "http", &want, &found) == 0 && !found->ai_next);
    struct sockaddr_in *in = (struct sockaddr_in *)found->ai_addr;
    CHECK(in->sin_addr.s_addr == ip("127.0.0.1") && in->sin_port == htons(80));
    freeaddrinfo(found);
    CHECK(getaddrinfo("localhost", "nothing", &want, &found) == EAI_SERVICE);
}

// ── Les erreurs ──
static void test_errors(void)
{
    struct sockaddr_in a = make_address(ip("127.0.0.1"), 5000), b;
    CHECK(FAILS_WITH(socket(99, SOCK_STREAM, 0), EPROTONOSUPPORT));
    CHECK(FAILS_WITH(socket(AF_INET, SOCK_STREAM, IPPROTO_UDP), EPROTONOSUPPORT));
    CHECK(FAILS_WITH(socket(AF_INET, 3, 0), EPROTONOSUPPORT));
    int file = open("/etc/motd", O_RDONLY);
    CHECK(FAILS_WITH(bind_to(file, &a), ENOTSOCK) && FAILS_WITH(listen(file, 1), ENOTSOCK));
    CHECK(FAILS_WITH(accept(file, 0, 0), ENOTSOCK) && FAILS_WITH(shutdown(file, SHUT_RDWR), ENOTSOCK));
    close(file);
    CHECK(FAILS_WITH(bind_to(100, &a), EBADF));

    // Personne n'écoute ce port : refusé tout de suite
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    CHECK(FAILS_WITH(connect_to(fd, &a), ECONNREFUSED));
    CHECK(FAILS_WITH(read(fd, &b, 1), ENOTCONN));
    CHECK(FAILS_WITH(peer_name(fd, &b), ENOTCONN));
    close(fd);

    // Un port pris, une adresse qui n'est pas à nous, une famille inconnue
    int x = socket(AF_INET, SOCK_STREAM, 0), y = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(bind_to(x, &a) == 0 && listen(x, 4) == 0);
    CHECK(FAILS_WITH(bind_to(y, &a), EADDRINUSE));
    CHECK(FAILS_WITH(bind_to(x, &a), EINVAL));
    b = make_address(ip("192.0.2.1"), 5003);
    CHECK(FAILS_WITH(bind_to(y, &b), EADDRNOTAVAIL));
    b.sin_family = 10;
    CHECK(FAILS_WITH(bind_to(y, &b), EPROTONOSUPPORT) && FAILS_WITH(connect_to(y, &b), EPROTONOSUPPORT));
    close(x);
    close(y);
    // Fermé, le port est de nouveau libre
    x = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(bind_to(x, &a) == 0);
    close(x);

    // Les ports en dessous de 1024 sont à root
    pid_t pid = fork();
    if (pid == 0) {
        setuid(1000);
        int s = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in low = make_address(0, 80);
        struct interface_info info;
        CHECK(FAILS_WITH(bind_to(s, &low), EACCES));
        CHECK(network(NETWORK_GET, 1, &info) == 1);
        CHECK(FAILS_WITH(network(NETWORK_SET, 0, &info), EPERM));
        CHECK(FAILS_WITH(network(NETWORK_DHCP, 0, &info), EPERM));
        exit(0);
    }
    CHECK(wait_child(pid) == 0);
}

// ── UDP ──
static void test_udp(void)
{
    int a = socket(AF_INET, SOCK_DGRAM, 0), b = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in here = make_address(ip("127.0.0.1"), 5001), from, name;
    char buffer[64];
    CHECK(a >= 0 && b >= 0 && bind_to(a, &here) == 0);
    CHECK(send_to(b, "first", 5, &here) == 5 && send_to(b, "second", 6, &here) == 6);
    CHECK(socket_name(b, &name) == 0 && name.sin_port != 0);
    CHECK(receive_from(a, buffer, sizeof(buffer), &from) == 5 && !memcmp(buffer, "first", 5));
    CHECK(from.sin_addr.s_addr == ip("127.0.0.1") && from.sin_port == name.sin_port);
    CHECK(receive_from(a, buffer, 3, &from) == 3 && !memcmp(buffer, "sec", 3));    // coupé
    CHECK(set_timeout(a, 200) == 0 && FAILS_WITH(read(a, buffer, sizeof(buffer)), ETIMEDOUT));
    // Sans destination, write ne sait pas où aller
    CHECK(FAILS_WITH(write(b, "x", 1), ENOTCONN));
    static char big[2000];
    CHECK(FAILS_WITH(send_to(a, big, sizeof(big), &here), EMSGSIZE));
    // Connectée : write marche, et la réponse ne vient que de là
    CHECK(connect_to(b, &here) == 0 && write(b, "third", 5) == 5);
    CHECK(read(a, buffer, sizeof(buffer)) == 5 && !memcmp(buffer, "third", 5));
    // Un port fermé : ICMP le dit, et la lecture suivante rend l'erreur
    int c = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in closed = make_address(ip("127.0.0.1"), 5009);
    CHECK(connect_to(c, &closed) == 0 && write(c, "?", 1) == 1);
    CHECK(set_timeout(c, 1000) == 0 && FAILS_WITH(read(c, buffer, 1), ECONNREFUSED));
    close(a);
    close(b);
    close(c);
}

// ── ICMP : des échos, comme ping ──
static void echo(const char *to)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    uint8_t message[16] = { 8, 0, 0, 0, 0, 0, 0, 42 }, reply[64];
    struct sockaddr_in address = make_address(ip(to), 0), from;
    CHECK(fd >= 0 && set_timeout(fd, 2000) == 0);
    memcpy(message + 8, "denyx!!", 8);
    CHECK(send_to(fd, message, sizeof(message), &address) == sizeof(message));
    CHECK(receive_from(fd, reply, sizeof(reply), &from) == sizeof(message));
    CHECK(reply[0] == 0 && reply[7] == 42 && !memcmp(reply + 8, "denyx!!", 8));
    CHECK(from.sin_addr.s_addr == ip(to));
    message[0] = 13;                    // seulement des échos
    CHECK(FAILS_WITH(send_to(fd, message, sizeof(message), &address), EINVAL));
    close(fd);
}

static void test_icmp(void)
{
    echo("127.0.0.1");
    echo("10.0.2.15");
    echo("10.0.2.2");
}

// ── TCP ──
#define LOCAL_SIZE (1 << 20)

// Le serveur : compte ce qu'il reçoit jusqu'à la fin, vérifie, et répond le total
static void serve_one(int listener)
{
    struct sockaddr_in from;
    int fd = accept_from(listener, &from);
    CHECK(fd >= 0 && from.sin_addr.s_addr == ip("127.0.0.1"));
    uint8_t buffer[5000];
    long total = 0, n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        for (long i = 0; i < n; i++, total++)
            CHECK(buffer[i] == pattern(total));
    CHECK(n == 0);
    char text[32];
    int length = snprintf(text, sizeof(text), "got %ld", total);
    CHECK(write_all(fd, text, (size_t)length) == length);
    close(fd);
}

static void test_tcp_local(void)
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in here = make_address(0, 5002), to = make_address(ip("127.0.0.1"), 5002);
    struct sockaddr_in name;
    CHECK(bind_to(listener, &here) == 0 && listen(listener, 8) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        serve_one(listener);
        exit(0);
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(connect_to(fd, &to) == 0);
    CHECK(FAILS_WITH(connect_to(fd, &to), EISCONN));
    CHECK(peer_name(fd, &name) == 0 && name.sin_port == htons(5002));
    CHECK(socket_name(fd, &name) == 0 && name.sin_addr.s_addr == ip("127.0.0.1") && ntohs(name.sin_port) >= 49152);
    static uint8_t data[LOCAL_SIZE];
    for (long i = 0; i < LOCAL_SIZE; i++)
        data[i] = pattern(i);
    CHECK(write_all(fd, data, LOCAL_SIZE) == LOCAL_SIZE);
    CHECK(shutdown(fd, SHUT_WR) == 0);
    char text[32] = { 0 };
    long n, at = 0;
    while ((n = read(fd, text + at, sizeof(text) - 1 - (size_t)at)) > 0)
        at += n;
    CHECK(n == 0 && !strcmp(text, "got 1048576"));
    close(fd);
    CHECK(wait_child(pid) == 0);

    // Beaucoup de connexions de suite : les ports et la mémoire doivent suivre
    pid = fork();
    if (pid == 0) {
        for (int i = 0; i < 30; i++)
            serve_one(listener);
        exit(0);
    }
    for (int i = 0; i < 30; i++) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(connect_to(fd, &to) == 0);
        CHECK(write_all(fd, data, 1000) == 1000 && shutdown(fd, SHUT_WR) == 0);
        at = 0;
        memset(text, 0, sizeof(text));
        while ((n = read(fd, text + at, sizeof(text) - 1 - (size_t)at)) > 0)
            at += n;
        CHECK(!strcmp(text, "got 1000"));
        close(fd);
    }
    CHECK(wait_child(pid) == 0);

    // accept attend : un signal l'arrête
    pid = fork();
    if (pid == 0) {
        accept(listener, 0, 0);
        exit(3);
    }
    sleep_ms(200);
    kill(pid, SIGINT);
    CHECK(WTERMSIG(wait_child(pid)) == SIGINT);
    // Avec un délai, il abandonne
    CHECK(set_timeout(listener, 100) == 0 && FAILS_WITH(accept(listener, 0, 0), ETIMEDOUT));
    close(listener);
    CHECK(FAILS_WITH(connect_to(socket(AF_INET, SOCK_STREAM, 0), &to), ECONNREFUSED));
}

// Vers le serveur de QEMU : tout ce qu'on envoie revient
#define ECHO_SIZE 300000

static void test_tcp_echo(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = make_address(ip(SERVER), 80);
    CHECK(fd >= 0 && connect_to(fd, &to) == 0);
    CHECK(write_all(fd, "ECHO\n", 5) == 5);
    pid_t pid = fork();
    if (pid == 0) {
        static uint8_t data[ECHO_SIZE];
        for (long i = 0; i < ECHO_SIZE; i++)
            data[i] = pattern(i);
        CHECK(write_all(fd, data, ECHO_SIZE) == ECHO_SIZE);
        CHECK(shutdown(fd, SHUT_WR) == 0);
        exit(0);
    }
    uint8_t buffer[4096];
    long total = 0, n;
    CHECK(set_timeout(fd, 20000) == 0);
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        for (long i = 0; i < n; i++, total++)
            CHECK(buffer[i] == pattern(total));
    if (n != 0 || total != ECHO_SIZE)
        printf("echo: %ld bytes, then %ld\n", total, n);
    CHECK(n == 0 && total == ECHO_SIZE);
    CHECK(wait_child(pid) == 0);
    close(fd);
}

// Les programmes : wget, ping
static int run(char **argv)
{
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        dup2(null, 2);
        execv(argv[0], argv);
        _exit(127);
    }
    return wait_child(pid);
}

static void test_programs(void)
{
    CHECK(run((char *[]){ "/bin/wget", "-O", "/tmp/page", "http://" SERVER "/size/200000", 0 }) == 0);
    int fd = open("/tmp/page", O_RDONLY);
    static uint8_t page[200001];
    long total = 0, n;
    while ((n = read(fd, page + total, sizeof(page) - (size_t)total)) > 0)
        total += n;
    CHECK(total == 200000);
    for (long i = 0; i < total; i++)
        CHECK(page[i] == pattern(i));
    close(fd);
    unlink("/tmp/page");
    CHECK(run((char *[]){ "/bin/wget", "-O", "/tmp/page", "http://" SERVER "/missing", 0 }) != 0);
    CHECK(run((char *[]){ "/bin/ping", "-c", "2", "-i", "200", "10.0.2.2", 0 }) == 0);
    CHECK(run((char *[]){ "/bin/ping", "-c", "1", "-i", "300", "10.0.2.77", 0 }) != 0);
    CHECK(run((char *[]){ "/bin/ifconfig", 0 }) == 0);
    CHECK(run((char *[]){ "/bin/host", "localhost", 0 }) == 0);
}

// Changer l'adresse à la main, puis la redemander à DHCP
static void test_configuration(void)
{
    struct interface_info info;
    CHECK(network(NETWORK_GET, 1, &info) == 1);
    info.address = ip("10.0.2.20");
    info.netmask = ip("255.255.0.255");             // pas un masque
    CHECK(FAILS_WITH(network(NETWORK_SET, 0, &info), EINVAL));
    info.netmask = ip("255.255.255.0");
    CHECK(network(NETWORK_SET, 0, &info) == 0);
    CHECK(network(NETWORK_GET, 1, &info) == 1 && info.address == ip("10.0.2.20") && !info.dhcp);
    echo("10.0.2.2");
    CHECK(network(NETWORK_DHCP, 0, &info) == 0);
    int found = 0;
    for (int tries = 0; tries < 50 && !found; tries++) {
        sleep_ms(100);
        CHECK(network(NETWORK_GET, 1, &info) == 1);
        found = info.address == ip("10.0.2.15");
    }
    CHECK(found);
    echo("10.0.2.2");
}

int main(void)
{
    if (geteuid()) {
        printf("nettest: only root can run it\n");
        return 1;
    }
    test_interfaces();
    test_addresses();
    test_errors();
    test_udp();
    test_icmp();
    test_tcp_local();
    test_tcp_echo();
    test_programs();
    test_configuration();
    printf("network test passed\n");
    return 0;
}
