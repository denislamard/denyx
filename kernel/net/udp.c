// kernel/net/udp.c : des messages, sans garantie
//
// UDP ajoute seulement des numéros de port à IP, pour savoir à quel programme le
// message est destiné. Il peut se perdre, arriver deux fois ou dans le désordre :
// c'est au programme de s'en occuper (DNS redemande, par exemple).
//
// L'en-tête (8 octets) : port de départ, port d'arrivée, longueur, somme de contrôle
// (calculée avec un « pseudo-en-tête » qui reprend les adresses IP).
#include "net/socket.h"
#include "lib/memory.h"

#define DHCP_CLIENT_PORT 68

int udp_send(struct socket *s, uint32_t to, uint16_t port, const void *data, int length)
{
    uint8_t message[MTU];
    if (length > MTU - IP_HEADER - 8)
        return ERROR_MESSAGE_TOO_BIG;
    uint32_t source = s->local_address;
    if (!source && !ipv4_route(to, &source))
        return ERROR_NETWORK_UNREACHABLE;
    put16(message, s->local_port);
    put16(message + 2, port);
    put16(message + 4, (uint16_t)(8 + length));
    put16(message + 6, 0);
    memcpy(message + 8, data, (size_t)length);
    uint16_t sum = checksum_end(checksum_add(ipv4_pseudo_header(source, to, PROTOCOL_UDP,
                                                                8 + length),
                                             message, (size_t)(8 + length)));
    put16(message + 6, sum ? sum : 0xFFFF);     // 0 voudrait dire « pas de somme »
    return ipv4_send(source, to, PROTOCOL_UDP, message, 8 + length);
}

void udp_receive(const struct ip_packet *p)
{
    if (p->length < 8)
        return;
    const uint8_t *h = p->data;
    int length = get16(h + 4);
    if (length < 8 || length > p->length)
        return;
    if (get16(h + 6) && checksum_end(checksum_add(ipv4_pseudo_header(p->source, p->destination,
                                                                     PROTOCOL_UDP, length),
                                                  h, (size_t)length)) != 0)
        return;
    uint16_t from = get16(h), to = get16(h + 2);
    if (to == DHCP_CLIENT_PORT && !p->device->loopback) {
        dhcp_receive(p->device, h + 8, length - 8);
        return;
    }
    // La socket la plus précise : connectée à cet expéditeur, sinon à l'écoute du port
    struct socket *best = 0;
    for (struct socket *s = all_sockets; s; s = s->next) {
        if (s->protocol != PROTOCOL_UDP || s->local_port != to
            || (s->local_address && s->local_address != p->destination))
            continue;
        if (s->connected && (s->remote_address != p->source || s->remote_port != from))
            continue;
        if (!best || s->connected)
            best = s;
    }
    if (best)
        socket_deliver(best, p->source, from, h + 8, length - 8);
    else if (ipv4_is_local(p->destination))     // pas pour un message à tout le monde
        icmp_unreachable(p, 3);
}
