// sys/socket.h : les sockets
//
// Une « socket » est un bout de conversation avec un autre ordinateur, ou avec un
// autre programme du même. Elle s'ouvre comme un fichier : read, write et close
// marchent dessus. Les adresses sont des struct sockaddr_in (netinet/in.h), passées
// comme des struct sockaddr, avec leur taille :
//   struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(80) };
//   connect(fd, (struct sockaddr *)&a, sizeof(a));
#ifndef _SYS_SOCKET_H
#define _SYS_SOCKET_H

#include <sys/types.h>

typedef unsigned socklen_t;
typedef unsigned short sa_family_t;

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

#define AF_UNSPEC   0
#define AF_INET     2           // IPv4, la seule famille de denyx
#define PF_INET     AF_INET
#define SOCK_STREAM 1           // TCP : un flot d'octets, dans l'ordre, sans perte
#define SOCK_DGRAM  2           // UDP : des messages séparés, qui peuvent se perdre

// shutdown : ne plus lire, ne plus écrire (l'autre voit la fin), ou les deux
#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

// setsockopt : niveau SOL_SOCKET, puis l'une de celles-ci
#define SOL_SOCKET   1
#define SO_REUSEADDR 2          // un int ; sans effet ici
#define SO_BROADCAST 6          // un int ; sans effet ici
#define SO_RCVTIMEO  20         // une struct timeval : read échoue avec ETIMEDOUT
#define SO_SNDTIMEO  21

int socket(int family, int type, int protocol);         // AF_INET, SOCK_..., 0
int connect(int fd, const struct sockaddr *to, socklen_t length);
int bind(int fd, const struct sockaddr *local, socklen_t length);
int listen(int fd, int backlog);                        // backlog : combien en attente
int accept(int fd, struct sockaddr *from, socklen_t *length);   // from peut être 0
ssize_t send(int fd, const void *data, size_t size, int flags);    // flags : 0
ssize_t recv(int fd, void *data, size_t size, int flags);
ssize_t sendto(int fd, const void *data, size_t size, int flags,
               const struct sockaddr *to, socklen_t length);
ssize_t recvfrom(int fd, void *data, size_t size, int flags,
                 struct sockaddr *from, socklen_t *length);
int shutdown(int fd, int how);
int getsockname(int fd, struct sockaddr *a, socklen_t *length);    // notre adresse
int getpeername(int fd, struct sockaddr *a, socklen_t *length);    // celle de l'autre
int setsockopt(int fd, int level, int option, const void *value, socklen_t length);

#endif
