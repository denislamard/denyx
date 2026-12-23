// kernel/net/socket.h : les sockets, entre les programmes et les protocoles
#ifndef SOCKET_H
#define SOCKET_H

#include "fs/file.h"
#include "net/net.h"

#define DATAGRAM_LIMIT 65536        // octets de messages en attente, au-delà on les perd

// Un message reçu, UDP ou ICMP, en attente d'être lu
struct datagram {
    struct datagram *next;
    uint32_t address;               // de qui
    uint16_t port;
    int length;
    uint8_t data[];
};

struct tcp;

struct socket {
    struct node node;               // ce que voit la table des fichiers ouverts
    int type, protocol;             // SOCKET_..., PROTOCOL_...
    uint32_t local_address, remote_address;
    uint16_t local_port, remote_port;   // pour ICMP, local_port est le numéro des échos
    int connected;                  // UDP : remote_... est la destination par défaut
    int read_closed, write_closed;  // après SYS_SHUTDOWN
    uint32_t receive_timeout, send_timeout;     // millisecondes, 0 = sans limite
    int error;                      // à rendre à la prochaine lecture (ICMP « port fermé »)

    struct datagram *first, *last;  // UDP et ICMP
    int queued;                     // octets

    struct tcp *tcp;                // TCP, une fois connectée ou en écoute
    struct thread_queue changed;    // ceux qui attendent qu'il se passe quelque chose
    struct socket *next;            // dans la liste de toutes
};

extern struct socket *all_sockets;

// Un message arrivé pour cette socket (sous net_lock)
void socket_deliver(struct socket *s, uint32_t address, uint16_t port, const void *data,
                    int length);
// Un port libre, entre 49152 et 65535, pour ce protocole
uint16_t socket_free_port(int protocol);
int socket_port_used(int protocol, uint32_t address, uint16_t port);

// Les appels système (syscall.c). Les adresses sont celles du programme.
int socket_open(struct file_table *t, int family, int type, int protocol);
int socket_bind(struct node *n, const struct socket_address *a);
int socket_connect(struct node *n, const struct socket_address *a);
int socket_listen(struct node *n, int backlog);
int socket_accept(struct file_table *t, struct node *n, struct socket_address *from);
int64_t socket_send_to(struct node *n, const void *data, uint64_t length,
                       const struct socket_address *to);
int64_t socket_receive_from(struct node *n, void *data, uint64_t length,
                            struct socket_address *from);
int socket_shutdown(struct node *n, int how);
int socket_name(struct node *n, struct socket_address *a, int peer);
int socket_set_option(struct node *n, int level, int name, const void *value, int length);
int socket_describe(char *text, int size);      // pour /proc/sockets
int network_call(int action, uint64_t argument, struct interface_info *info);

// Envoyer, sous net_lock
int icmp_send(struct socket *s, uint32_t to, const uint8_t *data, int length);
int udp_send(struct socket *s, uint32_t to, uint16_t port, const void *data, int length);

// tcp.c, appelé par socket.c sous net_lock
int tcp_connect(struct socket *s);
int tcp_listen(struct socket *s, int backlog);
int tcp_accept(struct socket *s, struct tcp **accepted);
void tcp_attach(struct tcp *t, struct socket *s);
int64_t tcp_read(struct socket *s, void *data, uint64_t length);
int64_t tcp_write(struct socket *s, const void *data, uint64_t length);
int tcp_poll(struct socket *s);                  // POLL_... : ce qui ne ferait pas attendre
void tcp_shutdown_write(struct socket *s);
void tcp_close(struct socket *s);               // la socket est fermée
void tcp_remote(struct tcp *t, uint32_t *address, uint16_t *port);
int tcp_port_used(uint32_t address, uint16_t port);
int tcp_describe(char *text, int size);

#endif
