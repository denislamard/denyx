// netdb.h : trouver l'adresse d'un nom (« example.com »)
//
// Dans l'ordre : c'est déjà une adresse (« 10.0.2.2 ») ; /etc/hosts ; « localhost » ;
// puis un serveur DNS, celui de /etc/resolv.conf (« nameserver 1.1.1.1 ») ou celui
// que DHCP a donné à une carte. Seulement des adresses IPv4.
#ifndef _NETDB_H
#define _NETDB_H

#include <netinet/in.h>

// ── La manière ancienne, simple ──
struct hostent {
    char *h_name;
    char **h_aliases;
    int h_addrtype;                     // AF_INET
    int h_length;                       // 4
    char **h_addr_list;                 // des struct in_addr, terminées par 0
};
#define h_addr h_addr_list[0]
struct hostent *gethostbyname(const char *name);        // 0 : voir h_errno
extern int h_errno;
#define HOST_NOT_FOUND 1
#define TRY_AGAIN      2
#define NO_RECOVERY    3
#define NO_DATA        4
const char *hstrerror(int error);

// ── La manière de POSIX ──
//   struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *found;
//   if (getaddrinfo("example.com", "80", &want, &found) == 0) {
//       connect(fd, found->ai_addr, found->ai_addrlen);
//       freeaddrinfo(found);
//   }
struct addrinfo {
    int ai_flags;                       // AI_...
    int ai_family;                      // AF_INET
    int ai_socktype;                    // SOCK_STREAM, SOCK_DGRAM, ou 0 : les deux
    int ai_protocol;
    socklen_t ai_addrlen;
    struct sockaddr *ai_addr;
    char *ai_canonname;
    struct addrinfo *ai_next;
};
#define AI_PASSIVE     1                // sans nom : INADDR_ANY, pour bind
#define AI_CANONNAME   2
#define AI_NUMERICHOST 4                // seulement une adresse écrite en chiffres
#define AI_NUMERICSERV 0x400
// Les erreurs de getaddrinfo (pas dans errno)
#define EAI_BADFLAGS (-1)
#define EAI_NONAME   (-2)               // ce nom n'a pas d'adresse
#define EAI_AGAIN    (-3)               // le DNS ne répond pas
#define EAI_FAIL     (-4)
#define EAI_FAMILY   (-6)
#define EAI_SOCKTYPE (-7)
#define EAI_SERVICE  (-8)               // port inconnu
#define EAI_MEMORY   (-10)
#define EAI_SYSTEM   (-11)              // voir errno
// service : un port en chiffres, ou http, https, ftp, ssh, telnet, smtp, domain
int getaddrinfo(const char *name, const char *service, const struct addrinfo *want,
                struct addrinfo **found);
void freeaddrinfo(struct addrinfo *list);
const char *gai_strerror(int error);

#endif
