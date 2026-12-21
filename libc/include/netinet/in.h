// netinet/in.h : les adresses IPv4
//
// Une adresse IPv4 et un port s'écrivent comme sur le réseau, l'octet de poids fort en
// premier (« big endian ») : sur un PC, 10.0.2.2 vaut 0x0202000A. htonl et htons
// passent d'un nombre ordinaire à cet ordre, ntohl et ntohs reviennent.
#ifndef _NETINET_IN_H
#define _NETINET_IN_H

#include <stdint.h>
#include <sys/socket.h>

typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

struct in_addr {
    in_addr_t s_addr;
};

struct sockaddr_in {
    sa_family_t sin_family;             // AF_INET
    in_port_t sin_port;                 // htons(80)
    struct in_addr sin_addr;            // INADDR_ANY : n'importe laquelle des nôtres
    unsigned char sin_zero[8];
};

#define INADDR_ANY       ((in_addr_t)0x00000000)
#define INADDR_BROADCAST ((in_addr_t)0xFFFFFFFF)
#define INADDR_LOOPBACK  ((in_addr_t)0x7F000001)       // 127.0.0.1, avant htonl

#define IPPROTO_IP   0
#define IPPROTO_ICMP 1          // avec SOCK_DGRAM : des « échos », pour ping
#define IPPROTO_TCP  6
#define IPPROTO_UDP  17

uint16_t htons(uint16_t v);
uint16_t ntohs(uint16_t v);
uint32_t htonl(uint32_t v);
uint32_t ntohl(uint32_t v);

#endif
