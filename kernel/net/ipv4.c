// kernel/net/ipv4.c : les paquets IP, d'un ordinateur à l'autre
//
// L'en-tête IPv4 (20 octets, sans options) :
//   1   version 4 et longueur de l'en-tête (5 × 4 octets) : 0x45
//   1   qualité de service, ignorée
//   2   longueur totale, en-tête compris
//   2   numéro du paquet, 2 : bits et position s'il a été coupé en morceaux
//   1   durée de vie (TTL) : chaque routeur enlève 1, et le jette à 0
//   1   protocole : 1 ICMP, 6 TCP, 17 UDP
//   2   somme de contrôle de l'en-tête
//   4   adresse de départ, 4 adresse d'arrivée
//
// Choisir la route : si l'adresse est sur le même réseau qu'une de nos cartes (même
// début, d'après le masque), on l'envoie directement ; sinon à la passerelle, qui
// fera suivre. On ne coupe jamais un paquet en morceaux, et on jette ceux qui l'ont
// été : TCP s'arrange pour ne pas en avoir besoin.
#include "net/net.h"
#include "lib/memory.h"
#include "lib/random.h"

#define TTL 64

static uint16_t next_id;

uint32_t ipv4_pseudo_header(uint32_t source, uint32_t destination, int protocol, int length)
{
    uint8_t p[12];
    put32(p, source);
    put32(p + 4, destination);
    p[8] = 0;
    p[9] = (uint8_t)protocol;
    put16(p + 10, (uint16_t)length);
    return checksum_add(0, p, sizeof(p));
}

static int is_broadcast(const struct net_device *d, uint32_t a)
{
    return a == BROADCAST || (d->netmask && d->address && a == (d->address | ~d->netmask));
}

int ipv4_is_local(uint32_t a)
{
    if (a >> 24 == 127)
        return 1;
    for (struct net_device *d = net_devices; d; d = d->next)
        if (!d->gone && d->address && d->address == a)
            return 1;
    return 0;
}

static struct net_device *loopback_device(void)
{
    for (struct net_device *d = net_devices; d; d = d->next)
        if (d->loopback)
            return d;
    return 0;
}

struct net_device *ipv4_route(uint32_t destination, uint32_t *source)
{
    struct net_device *found = 0;
    if (ipv4_is_local(destination))
        found = loopback_device();
    // D'abord un réseau où il se trouve, sinon une passerelle
    for (struct net_device *d = net_devices; d && !found; d = d->next)
        if (!d->loopback && !d->gone && d->link && d->address
            && ((destination ^ d->address) & d->netmask) == 0)
            found = d;
    for (struct net_device *d = net_devices; d && !found; d = d->next)
        if (!d->loopback && !d->gone && d->link && d->address
            && (d->gateway || destination == BROADCAST))
            found = d;
    if (found && source)
        *source = found->loopback ? (ipv4_is_local(destination) && destination >> 24 != 127
                                     ? destination : IP(127, 0, 0, 1))
                                  : found->address;
    return found;
}

int ipv4_send_on(struct net_device *d, uint32_t source, uint32_t destination, int protocol,
                 const void *data, int length)
{
    if (length > MTU - IP_HEADER)
        return ERROR_MESSAGE_TOO_BIG;
    uint8_t frame[MAX_FRAME];
    uint8_t *h = frame + ETHERNET_HEADER;
    h[0] = 0x45;
    h[1] = 0;
    put16(h + 2, (uint16_t)(IP_HEADER + length));
    put16(h + 4, next_id++);
    put16(h + 6, 0x4000);               // « ne pas couper »
    h[8] = TTL;
    h[9] = (uint8_t)protocol;
    put16(h + 10, 0);
    put32(h + 12, source);
    put32(h + 16, destination);
    put16(h + 10, checksum_end(checksum_add(0, h, IP_HEADER)));
    memcpy(h + IP_HEADER, data, (size_t)length);
    int total = ETHERNET_HEADER + IP_HEADER + length;

    if (d->loopback || is_broadcast(d, destination))
        return ethernet_send(d, broadcast_mac, 0x0800, frame, total);
    // Hors de notre réseau : c'est la passerelle qu'il faut trouver
    uint32_t neighbor = d->netmask && ((destination ^ d->address) & d->netmask) == 0
                      ? destination : d->gateway;
    if (!neighbor)
        return ERROR_NETWORK_UNREACHABLE;
    return arp_send(d, neighbor, frame, total);
}

int ipv4_send(uint32_t source, uint32_t destination, int protocol, const void *data, int length)
{
    uint32_t chosen;
    struct net_device *d = ipv4_route(destination, &chosen);
    if (!d)
        return ERROR_NETWORK_UNREACHABLE;
    return ipv4_send_on(d, source ? source : chosen, destination, protocol, data, length);
}

void ipv4_receive(struct net_device *d, const uint8_t *h, int length)
{
    if (length < IP_HEADER || h[0] >> 4 != 4)
        return;
    int header = (h[0] & 15) * 4, total = get16(h + 2);
    if (header < IP_HEADER || total < header || total > length
        || checksum_end(checksum_add(0, h, (size_t)header)) != 0)
        return;
    if (get16(h + 6) & 0x3FFF)          // un morceau de paquet : pas pris en charge
        return;
    struct ip_packet p = {
        .device = d, .source = get32(h + 12), .destination = get32(h + 16),
        .protocol = h[9], .ttl = h[8], .data = h + header, .length = total - header,
        .header = h,
    };
    // Pour nous ? Tant qu'on n'a pas d'adresse, on accepte tout (la réponse de DHCP
    // arrive à l'adresse qu'il va nous donner)
    int ours = d->loopback ? ipv4_is_local(p.destination)
             : !d->address || p.destination == d->address || is_broadcast(d, p.destination);
    if (!ours)
        return;
    if (p.protocol == PROTOCOL_ICMP)
        icmp_receive(&p);
    else if (p.protocol == PROTOCOL_UDP)
        udp_receive(&p);
    else if (p.protocol == PROTOCOL_TCP)
        tcp_receive(&p);
}
