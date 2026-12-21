// kernel/net/ethernet.c : les trames, entre deux cartes du même réseau local
//
// Une trame Ethernet commence par 14 octets :
//   6 octets   l'adresse MAC du destinataire (FF:FF:FF:FF:FF:FF : tout le monde)
//   6 octets   celle de l'expéditeur
//   2 octets   ce qu'elle transporte : 0x0800 IPv4, 0x0806 ARP
// La carte ajoute à la fin un code de contrôle, et l'enlève à l'arrivée.
#include "net/net.h"
#include "lib/memory.h"
#include "lib/string.h"

#define TYPE_IPV4 0x0800
#define TYPE_ARP  0x0806

const uint8_t broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

void ethernet_receive(struct net_device *d, uint8_t *frame, int length)
{
    // Pour nous, pour tout le monde, ou pour un groupe (le bit 0 du premier octet)
    if (!d->loopback && !memory_equal(frame, d->mac, 6) && !(frame[0] & 1))
        return;
    uint16_t type = get16(frame + 12);
    if (type == TYPE_IPV4)
        ipv4_receive(d, frame + ETHERNET_HEADER, length - ETHERNET_HEADER);
    else if (type == TYPE_ARP && !d->loopback)
        arp_receive(d, frame + ETHERNET_HEADER, length - ETHERNET_HEADER);
}

int ethernet_send(struct net_device *d, const uint8_t to[6], uint16_t type, uint8_t *frame,
                  int length)
{
    if (d->gone || !d->link || !d->send)
        return ERROR_NETWORK_DOWN;
    memcpy(frame, to, 6);
    memcpy(frame + 6, d->mac, 6);
    put16(frame + 12, type);
    int error = d->send(d, frame, length);
    if (!error) {
        d->sent++;
        d->sent_bytes += (uint64_t)length;
    }
    return error;
}
