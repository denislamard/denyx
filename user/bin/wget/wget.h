// wget.h : ce que les fichiers de wget partagent
#ifndef WGET_H
#define WGET_H

#include <stddef.h>
#include <sys/types.h>

// Une connexion au serveur : du TCP simple (http), ou chiffré par TLS (https).
// main.c lit et écrit de la même façon dans les deux cas.
struct connection {
    int fd;
    int secure;                         // 1 : tout passe par BearSSL (tls.c)
    const char *host;
};

// Ouvre la connexion. En cas d'échec, le message est déjà affiché : renvoie -1.
int connection_open(struct connection *c, const char *host, long port, int secure);
ssize_t connection_read(struct connection *c, void *buffer, size_t size);  // 0 : la fin
int connection_write(struct connection *c, const void *data, size_t size);
void connection_close(struct connection *c);

// tls.c
int tls_start(struct connection *c);    // la poignée de main, une fois TCP ouvert
ssize_t tls_read(void *buffer, size_t size);
int tls_write(const void *data, size_t size);
void tls_close(void);

#endif
