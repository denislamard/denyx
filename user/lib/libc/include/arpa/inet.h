// arpa/inet.h : écrire et lire une adresse IPv4 (« 10.0.2.2 »)
#ifndef _ARPA_INET_H
#define _ARPA_INET_H

#include <netinet/in.h>

#define INET_ADDRSTRLEN 16

int inet_aton(const char *text, struct in_addr *a);     // 1 si c'est une adresse
in_addr_t inet_addr(const char *text);                  // INADDR_NONE si ce n'en est pas une
char *inet_ntoa(struct in_addr a);                      // écrasé au prochain appel
// family : AF_INET seulement. pton renvoie 1 si c'est une adresse, ntop le texte.
int inet_pton(int family, const char *text, void *address);
const char *inet_ntop(int family, const void *address, char *text, socklen_t size);
#define INADDR_NONE ((in_addr_t)0xFFFFFFFF)

#endif
