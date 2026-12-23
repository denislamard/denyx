// libc/src/network.c : les sockets, les adresses IP, et les noms (DNS)
//
// Trouver l'adresse d'un nom comme « example.com », dans l'ordre :
//   1. c'est déjà une adresse : « 10.0.2.2 »
//   2. /etc/hosts, des lignes « adresse nom... » ; « localhost » y est
//   3. un serveur DNS : celui de /etc/resolv.conf (« nameserver 1.1.1.1 »), sinon
//      celui que DHCP a donné à une carte. On lui envoie une question en UDP, port 53.
//
// Une question DNS : un en-tête de 12 octets (numéro, drapeaux, nombre de questions et
// de réponses), puis le nom en morceaux (7 « example » 3 « com » 0), le type (1 : une
// adresse IPv4) et la classe (1 : Internet). La réponse reprend la question, suivie des
// réponses : nom, type, classe, durée de validité, taille, puis l'adresse.
#include "libc.h"
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <denyx/network.h>

// ── Les sockets : le noyau les connaît presque telles quelles ──
#define CALL(n, a, b, c) libc_result(syscall(n, (long)(a), (long)(b), (long)(c)))
int socket(int family, int type, int protocol) { return (int)CALL(SYS_SOCKET, family, type, protocol); }
int connect(int fd, const struct sockaddr *to, socklen_t n) { return (int)CALL(SYS_CONNECT, fd, to, n); }
int bind(int fd, const struct sockaddr *local, socklen_t n) { return (int)CALL(SYS_BIND, fd, local, n); }
int listen(int fd, int backlog) { return (int)CALL(SYS_LISTEN, fd, backlog, 0); }
int shutdown(int fd, int how) { return (int)CALL(SYS_SHUTDOWN, fd, how, 0); }
int accept(int fd, struct sockaddr *from, socklen_t *n) { return (int)CALL(SYS_ACCEPT, fd, from, from ? n : 0); }
int getsockname(int fd, struct sockaddr *a, socklen_t *n) { return (int)CALL(SYS_SOCKET_NAME, fd, a, n); }
int getpeername(int fd, struct sockaddr *a, socklen_t *n) { return (int)CALL(SYS_PEER_NAME, fd, a, n); }
int network(int action, long index, struct interface_info *info) { return (int)CALL(SYS_NETWORK, action, index, info); }
int wifi(int action, long number, void *data) { return (int)CALL(SYS_WIFI, action, number, data); }

_Static_assert(sizeof(struct sockaddr_in) == sizeof(struct socket_address), "sockaddr_in");
_Static_assert(AF_INET == FAMILY_INET && SOCK_STREAM == SOCKET_STREAM
               && SOCK_DGRAM == SOCKET_DATAGRAM, "socket constants");

ssize_t sendto(int fd, const void *data, size_t size, int flags, const struct sockaddr *to,
               socklen_t n)
{
    (void)flags;
    return libc_result(syscall6(SYS_SEND_TO, fd, (long)data, (long)size, 0, (long)to, to ? n : 0));
}

ssize_t recvfrom(int fd, void *data, size_t size, int flags, struct sockaddr *from, socklen_t *n)
{
    (void)flags;
    libc_flush_before_waiting();
    return libc_result(syscall6(SYS_RECEIVE_FROM, fd, (long)data, (long)size, 0, (long)from,
                                from ? (long)n : 0));
}

ssize_t send(int fd, const void *data, size_t size, int flags) { return sendto(fd, data, size, flags, 0, 0); }
ssize_t recv(int fd, void *data, size_t size, int flags) { return recvfrom(fd, data, size, flags, 0, 0); }

int setsockopt(int fd, int level, int option, const void *value, socklen_t n)
{
    return (int)libc_result(syscall6(SYS_SET_OPTION, fd, level, option, (long)value, n, 0));
}

int set_timeout(int fd, long ms)
{
    struct timeval t = { ms / 1000, ms % 1000 * 1000 };
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
}

uint16_t htons(uint16_t v) { return (uint16_t)(v << 8 | v >> 8); }
uint16_t ntohs(uint16_t v) { return htons(v); }
uint32_t htonl(uint32_t v) { return (uint32_t)htons((uint16_t)v) << 16 | htons((uint16_t)(v >> 16)); }
uint32_t ntohl(uint32_t v) { return htonl(v); }

struct sockaddr_in make_address(in_addr_t address, int port)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = address;
    a.sin_port = htons((uint16_t)port);
    return a;
}

// ── Les adresses écrites : « 10.0.2.2 », quatre nombres de 0 à 255 ──
int inet_aton(const char *s, struct in_addr *address)
{
    uint8_t bytes[4];
    for (int i = 0; i < 4; i++) {
        int value = 0, digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 4) {
            value = value * 10 + *s++ - '0';
            digits++;
        }
        if (!digits || value > 255 || (i < 3 && *s++ != '.'))
            return 0;
        bytes[i] = (uint8_t)value;
    }
    if (*s)
        return 0;
    memcpy(&address->s_addr, bytes, 4);        // déjà dans l'ordre du réseau
    return 1;
}

in_addr_t inet_addr(const char *text)
{
    struct in_addr a;
    return inet_aton(text, &a) ? a.s_addr : INADDR_NONE;
}

int inet_pton(int family, const char *text, void *address)
{
    if (family != AF_INET)
        return (int)libc_fail(EAFNOSUPPORT);
    return inet_aton(text, address);
}

const char *inet_ntop(int family, const void *address, char *text, socklen_t size)
{
    const uint8_t *b = address;
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return 0;
    }
    if (snprintf(text, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]) >= (int)size) {
        errno = ENOSPC;
        return 0;
    }
    return text;
}

char *inet_ntoa(struct in_addr a)
{
    static char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a, text, sizeof(text));
    return text;
}

// ── /etc/hosts et /etc/resolv.conf ──
// Le premier mot de la ligne où `name` apparaît après le premier, ou où le premier
// mot est `key`
static int find_in_file(const char *path, const char *key, const char *name, char *found,
                        size_t size)
{
    char *line = 0;
    size_t room = 0;
    int ok = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    while (!ok && getline(&line, &room, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        char *words[8];
        int count = 0;
        for (char *c = line; *c && *c != '#' && count < 8;) {
            while (*c == ' ' || *c == '\t')
                *c++ = 0;
            if (!*c || *c == '#')
                break;
            words[count++] = c;
            while (*c && *c != ' ' && *c != '\t' && *c != '#')
                c++;
            if (*c == '#')
                *c = 0;
        }
        if (count < 2)
            continue;
        const char *value = 0;
        if (key && !strcmp(words[0], key))
            value = words[1];
        for (int i = 1; !key && i < count; i++)
            if (!strcmp(words[i], name))
                value = words[0];
        if (value && strlen(value) < size) {
            memcpy(found, value, strlen(value) + 1);
            ok = 1;
        }
    }
    free(line);
    fclose(f);
    return ok;
}

int dns_server(struct in_addr *address)
{
    char text[64];
    if (find_in_file("/etc/resolv.conf", "nameserver", 0, text, sizeof(text))
        && inet_aton(text, address))
        return 1;
    struct interface_info info;
    for (int i = 0; network(NETWORK_GET, i, &info) == 1; i++)
        if (info.dns && info.link) {
            address->s_addr = info.dns;
            return 1;
        }
    return 0;
}

// ── DNS ──
#define DNS_PORT 53
#define DNS_TRIES 3
#define DNS_WAIT_MS 2000

// Écrit le nom en morceaux. Renvoie la taille, ou 0 s'il n'est pas valable.
static int write_name(uint8_t *out, const char *name)
{
    int at = 0;
    while (*name) {
        int length = 0;
        while (name[length] && name[length] != '.')
            length++;
        if (length == 0 || length > 63 || at + length + 2 > 255)
            return 0;
        out[at++] = (uint8_t)length;
        memcpy(out + at, name, (size_t)length);
        at += length;
        name += length;
        if (*name == '.')
            name++;
    }
    out[at++] = 0;
    return at;
}

// Saute un nom de la réponse : des morceaux, ou un renvoi (2 octets, 0xC0...) vers
// un nom déjà écrit plus haut
static int skip_name(const uint8_t *m, int length, int at)
{
    while (at < length) {
        if (m[at] == 0)
            return at + 1;
        if ((m[at] & 0xC0) == 0xC0)
            return at + 2;
        at += m[at] + 1;
    }
    return -1;
}

// Renvoie 0, ou la raison (un numéro d'errno)
static int ask_dns(struct in_addr server, const char *name, struct in_addr *address)
{
    uint8_t m[512];
    uint16_t id = (uint16_t)(time(0) ^ getpid() << 4 ^ (long)&m);
    memset(m, 0, 12);
    m[0] = (uint8_t)(id >> 8);
    m[1] = (uint8_t)id;
    m[2] = 1;                           // « cherche pour moi » (récursif)
    m[5] = 1;                           // une question
    int n = write_name(m + 12, name);
    if (!n)
        return EUNKNOWNHOST;
    n += 12;
    m[n++] = 0; m[n++] = 1;             // type A
    m[n++] = 0; m[n++] = 1;             // classe Internet
    int question = n;

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return errno;
    struct sockaddr_in to = make_address(server.s_addr, DNS_PORT);
    int error = 0;
    if (connect(fd, (struct sockaddr *)&to, sizeof(to)) < 0 || set_timeout(fd, DNS_WAIT_MS) < 0)
        error = errno;
    for (int attempt = 0; !error && attempt < DNS_TRIES; attempt++) {
        if (write(fd, m, (size_t)question) < 0) {
            error = errno;
            break;
        }
        uint8_t r[512];
        ssize_t got;
        // Une vieille réponse peut arriver : on ne garde que celle à notre numéro
        while ((got = read(fd, r, sizeof(r))) >= 12 && (r[0] != m[0] || r[1] != m[1]))
            ;
        if (got < 0 && errno == ETIMEDOUT)
            continue;
        if (got < 12) {
            error = got < 0 ? errno : EIO;
            break;
        }
        close(fd);
        if ((r[3] & 15) == 3)           // ce nom n'existe pas
            return EUNKNOWNHOST;
        int answers = r[6] << 8 | r[7], at = skip_name(r, (int)got, 12);
        if (at < 0)
            return EUNKNOWNHOST;
        at += 4;
        for (int i = 0; i < answers && at > 0 && at + 10 <= got; i++) {
            at = skip_name(r, (int)got, at);
            if (at < 0 || at + 10 > got)
                break;
            int type = r[at] << 8 | r[at + 1], size = r[at + 8] << 8 | r[at + 9];
            at += 10;
            if (type == 1 && size == 4 && at + 4 <= got) {
                memcpy(&address->s_addr, r + at, 4);
                return 0;
            }
            at += size;
        }
        return EUNKNOWNHOST;
    }
    close(fd);
    return error ? error : ETIMEDOUT;
}

int resolve(const char *name, struct in_addr *address)
{
    char text[64];
    struct in_addr server;
    if (inet_aton(name, address))
        return 0;
    if (find_in_file("/etc/hosts", 0, name, text, sizeof(text)) && inet_aton(text, address))
        return 0;
    if (!strcmp(name, "localhost")) {
        address->s_addr = htonl(INADDR_LOOPBACK);
        return 0;
    }
    if (!dns_server(&server))
        return (int)libc_fail(ENETUNREACH);
    int error = ask_dns(server, name, address);
    return error ? (int)libc_fail(error) : 0;
}

// ── netdb.h ──
int h_errno;

struct hostent *gethostbyname(const char *name)
{
    static struct in_addr address;
    static char *addresses[2] = { (char *)&address, 0 }, *aliases[1] = { 0 };
    static char host_name[256];
    static struct hostent h = { host_name, aliases, AF_INET, 4, addresses };
    if (resolve(name, &address) < 0) {
        h_errno = errno == EUNKNOWNHOST ? HOST_NOT_FOUND : TRY_AGAIN;
        return 0;
    }
    snprintf(host_name, sizeof(host_name), "%s", name);
    return &h;
}

const char *hstrerror(int error)
{
    switch (error) {
    case HOST_NOT_FOUND: return "unknown host";
    case TRY_AGAIN: return "name server not answering";
    case NO_RECOVERY: return "name server error";
    case NO_DATA: return "no address for this name";
    default: return "unknown error";
    }
}

static int service_port(const char *service, int numeric_only)
{
    static const struct { const char *name; int port; } known[] = {
        { "ftp", 21 }, { "ssh", 22 }, { "telnet", 23 }, { "smtp", 25 }, { "domain", 53 },
        { "http", 80 }, { "https", 443 },
    };
    char *end;
    long port = strtol(service, &end, 10);
    if (*service && !*end)
        return port >= 0 && port <= 65535 ? (int)port : -1;
    for (size_t i = 0; !numeric_only && i < sizeof(known) / sizeof(known[0]); i++)
        if (strcmp(service, known[i].name) == 0)
            return known[i].port;
    return -1;
}

int getaddrinfo(const char *name, const char *service, const struct addrinfo *want,
                struct addrinfo **found)
{
    struct addrinfo none = { 0 };
    want = want ? want : &none;
    if (want->ai_family != AF_UNSPEC && want->ai_family != AF_INET)
        return EAI_FAMILY;
    if (!name && !service)
        return EAI_NONAME;
    int port = service ? service_port(service, want->ai_flags & AI_NUMERICSERV) : 0;
    if (port < 0)
        return EAI_SERVICE;
    struct in_addr address;
    if (!name)
        address.s_addr = want->ai_flags & AI_PASSIVE ? INADDR_ANY : htonl(INADDR_LOOPBACK);
    else if (want->ai_flags & AI_NUMERICHOST ? !inet_aton(name, &address)
                                             : resolve(name, &address) < 0)
        return want->ai_flags & AI_NUMERICHOST || errno == EUNKNOWNHOST ? EAI_NONAME
             : errno == ETIMEDOUT ? EAI_AGAIN : EAI_SYSTEM;
    // Une réponse par sorte de socket demandée : TCP et UDP si l'on n'a rien dit
    int types[2] = { SOCK_STREAM, SOCK_DGRAM }, count = 2;
    if (want->ai_socktype) {
        types[0] = want->ai_socktype;
        count = 1;
    }
    *found = 0;
    for (int i = count - 1; i >= 0; i--) {
        struct block { struct addrinfo info; struct sockaddr_in a; char name[256]; } *b;
        b = calloc(1, sizeof(*b));
        if (!b) {
            freeaddrinfo(*found);
            return EAI_MEMORY;
        }
        b->a = make_address(address.s_addr, port);
        b->info = (struct addrinfo){
            .ai_family = AF_INET, .ai_socktype = types[i],
            .ai_protocol = types[i] == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP,
            .ai_addrlen = sizeof(b->a), .ai_addr = (struct sockaddr *)&b->a, .ai_next = *found,
        };
        if (want->ai_flags & AI_CANONNAME && name) {
            snprintf(b->name, sizeof(b->name), "%s", name);
            b->info.ai_canonname = b->name;
        }
        *found = &b->info;
    }
    return 0;
}

void freeaddrinfo(struct addrinfo *list)
{
    while (list) {
        struct addrinfo *next = list->ai_next;
        free(list);                     // l'adresse et le nom sont dans le même bloc
        list = next;
    }
}

const char *gai_strerror(int error)
{
    switch (error) {
    case EAI_NONAME: return "unknown host";
    case EAI_AGAIN: return "name server not answering";
    case EAI_FAMILY: return "address family not supported";
    case EAI_SOCKTYPE: return "socket type not supported";
    case EAI_SERVICE: return "unknown service";
    case EAI_MEMORY: return "out of memory";
    case EAI_SYSTEM: return strerror(errno);
    default: return "name lookup failed";
    }
}
