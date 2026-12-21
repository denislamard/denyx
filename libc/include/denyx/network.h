// denyx/network.h : régler les cartes réseau, et trouver une adresse simplement
#ifndef _DENYX_NETWORK_H
#define _DENYX_NETWORK_H

#include <netinet/in.h>
#include <denyx/syscall.h>              // NETWORK_..., struct interface_info

// NETWORK_GET : la carte n° index (1, ou 0 après la dernière). NETWORK_SET et
// NETWORK_DHCP : celle nommée dans info (root).
int network(int action, long index, struct interface_info *info);
// L'adresse d'un nom, comme gethostbyname. errno vaut EUNKNOWNHOST si le nom n'en a pas.
int resolve(const char *name, struct in_addr *address);
int dns_server(struct in_addr *address);            // 1 s'il y en a un
int set_timeout(int fd, long ms);                   // read échoue avec ETIMEDOUT ; 0 : jamais
// Une adresse et un port ordinaire (pas htons), prêts pour connect ou bind
struct sockaddr_in make_address(in_addr_t address, int port);

#endif
