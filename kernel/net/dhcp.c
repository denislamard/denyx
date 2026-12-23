// kernel/net/dhcp.c : demander une adresse au réseau
//
// Une carte qui vient d'être branchée n'a pas d'adresse. Elle crie à tout le réseau
// (de 0.0.0.0 vers 255.255.255.255, ports UDP 68 vers 67) :
//   DISCOVER   « y a-t-il un serveur DHCP ? »
//   OFFER      le serveur propose une adresse
//   REQUEST    « je prends celle-là »
//   ACK        accordé, pour une durée (le « bail ») ; avec le masque, la passerelle
//              et le serveur DNS
// À la moitié du bail, on redemande la même adresse pour la garder.
//
// Le message (240 octets, puis des options « numéro, longueur, valeur ») :
//   1 + 1 + 1 + 1   1 : question ; 1 : Ethernet ; 6 : taille de la MAC ; 0
//   4               le numéro de la démarche (xid), choisi au hasard
//   2 + 2           secondes écoulées ; drapeaux (0x8000 : réponds à tout le monde)
//   4 × 4           ciaddr notre adresse actuelle, yiaddr celle qu'on nous donne,
//                   siaddr, giaddr
//   16 + 64 + 128   notre MAC, puis des noms inutilisés
//   4               99.130.83.99, le « cookie magique » avant les options
#include "net/net.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "lib/random.h"

#define SERVER_PORT 67
#define CLIENT_PORT 68
#define MESSAGE     240
#define COOKIE      0x63825363u
enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, DECLINE = 4, ACK = 5, NAK = 6 };
enum {
    OPTION_MASK = 1, OPTION_ROUTER = 3, OPTION_DNS = 6, OPTION_REQUESTED = 50,
    OPTION_LEASE = 51, OPTION_TYPE = 53, OPTION_SERVER = 54, OPTION_LIST = 55, OPTION_END = 255,
};

static void schedule(struct net_device *d, uint64_t ms)
{
    d->dhcp_next = net_ticks_ms() + ms;
}

static void send_message(struct net_device *d, int type)
{
    uint8_t m[MESSAGE + 64];
    memset(m, 0, sizeof(m));
    m[0] = 1;
    m[1] = 1;
    m[2] = 6;
    put32(m + 4, d->dhcp_id);
    int renewing = d->dhcp == DHCP_RENEW;
    if (!renewing)
        put16(m + 10, 0x8000);          // sans adresse, on ne peut répondre qu'à tous
    if (renewing)
        put32(m + 12, d->address);
    memcpy(m + 28, d->mac, 6);
    put32(m + 236, COOKIE);
    uint8_t *o = m + MESSAGE;
    *o++ = OPTION_TYPE;
    *o++ = 1;
    *o++ = (uint8_t)type;
    if (type == REQUEST && !renewing) {
        *o++ = OPTION_REQUESTED;
        *o++ = 4;
        put32(o, d->dhcp_offer);
        o += 4;
        *o++ = OPTION_SERVER;
        *o++ = 4;
        put32(o, d->dhcp_server);
        o += 4;
    }
    *o++ = OPTION_LIST;
    *o++ = 3;
    *o++ = OPTION_MASK;
    *o++ = OPTION_ROUTER;
    *o++ = OPTION_DNS;
    *o++ = OPTION_END;
    int length = (int)(o - m);

    // En UDP, à la main : la carte n'a pas d'adresse, la route est connue d'avance
    uint8_t u[8 + sizeof(m)];
    uint32_t source = renewing ? d->address : 0;
    uint32_t to = renewing && d->dhcp_server ? d->dhcp_server : BROADCAST;
    put16(u, CLIENT_PORT);
    put16(u + 2, SERVER_PORT);
    put16(u + 4, (uint16_t)(8 + length));
    put16(u + 6, 0);
    memcpy(u + 8, m, (size_t)length);
    uint16_t sum = checksum_end(checksum_add(ipv4_pseudo_header(source, to, PROTOCOL_UDP,
                                                                8 + length),
                                             u, (size_t)(8 + length)));
    put16(u + 6, sum ? sum : 0xFFFF);
    if (renewing)
        ipv4_send(source, to, PROTOCOL_UDP, u, 8 + length);
    else
        ipv4_send_on(d, source, to, PROTOCOL_UDP, u, 8 + length);
}

static void discover(struct net_device *d)
{
    d->dhcp = DHCP_DISCOVER;
    random_fill(&d->dhcp_id, sizeof(d->dhcp_id));
    send_message(d, DISCOVER);
    // 1, 2, 4, 8 secondes entre deux essais, puis toutes les 16 secondes
    int shift = d->dhcp_tries < 4 ? d->dhcp_tries : 4;
    d->dhcp_tries++;
    schedule(d, 1000ull << shift);
}

void dhcp_start(struct net_device *d)
{
    if (d->loopback || d->gone)
        return;
    d->dhcp_tries = 0;
    if (d->link)
        discover(d);
    else {
        d->dhcp = DHCP_DISCOVER;
        schedule(d, 1000);
    }
}

void dhcp_stop(struct net_device *d)
{
    if (d->dhcp == DHCP_OFF)
        return;
    d->dhcp = DHCP_OFF;
    d->address = d->netmask = d->gateway = d->dns = 0;
}

static void print_address(struct net_device *d)
{
    uint32_t a = d->address, g = d->gateway;
    kprintf("%s: address %u.%u.%u.%u/%d, gateway %u.%u.%u.%u (DHCP)\n", d->name, a >> 24,
            a >> 16 & 255, a >> 8 & 255, a & 255, net_prefix_length(d->netmask), g >> 24,
            g >> 16 & 255, g >> 8 & 255, g & 255);
}

void dhcp_receive(struct net_device *d, const uint8_t *m, int length)
{
    if (d->dhcp == DHCP_OFF || d->dhcp == DHCP_BOUND || length < MESSAGE + 3 || m[0] != 2
        || get32(m + 4) != d->dhcp_id || !memory_equal(m + 28, d->mac, 6)
        || get32(m + 236) != COOKIE)
        return;
    int type = 0;
    uint32_t mask = 0, router = 0, dns = 0, server = 0, lease = 3600;
    for (int at = MESSAGE; at < length && m[at] != OPTION_END;) {
        int option = m[at];
        if (option == 0) {             // bourrage
            at++;
            continue;
        }
        if (at + 2 > length || at + 2 + m[at + 1] > length)
            break;
        int size = m[at + 1];
        const uint8_t *v = m + at + 2;
        if (option == OPTION_TYPE && size >= 1)
            type = v[0];
        else if (option == OPTION_MASK && size >= 4)
            mask = get32(v);
        else if (option == OPTION_ROUTER && size >= 4)
            router = get32(v);
        else if (option == OPTION_DNS && size >= 4)
            dns = get32(v);
        else if (option == OPTION_SERVER && size >= 4)
            server = get32(v);
        else if (option == OPTION_LEASE && size >= 4)
            lease = get32(v);
        at += 2 + size;
    }
    uint32_t offered = get32(m + 16);
    if (type == OFFER && d->dhcp == DHCP_DISCOVER && offered) {
        d->dhcp_offer = offered;
        d->dhcp_server = server;
        d->dhcp = DHCP_REQUEST;
        send_message(d, REQUEST);
        schedule(d, 3000);
    } else if (type == NAK) {
        d->address = d->netmask = d->gateway = d->dns = 0;
        dhcp_start(d);
    } else if (type == ACK && offered) {
        int changed = d->address != offered;
        d->address = offered;
        d->netmask = mask ? mask : IP(255, 255, 255, 0);
        d->gateway = router;
        d->dns = dns;
        if (server)
            d->dhcp_server = server;
        d->lease = lease < 60 ? 60 : lease;
        d->dhcp = DHCP_BOUND;
        d->dhcp_tries = 0;
        schedule(d, (uint64_t)d->lease * 1000 / 2);
        // Au démarrage, net_print le dira. Pour le Wi-Fi, c'est la commande wifi
        // qui le dit : ici, la ligne tomberait au milieu de ce que tape l'utilisateur.
        if (changed && net_started && !d->quiet)
            print_address(d);
    }
}

void dhcp_timer(void)
{
    uint64_t now = net_ticks_ms();
    for (struct net_device *d = net_devices; d; d = d->next) {
        if (d->dhcp == DHCP_OFF || d->gone || now < d->dhcp_next)
            continue;
        if (!d->link) {
            schedule(d, 1000);
            continue;
        }
        if (d->dhcp == DHCP_DISCOVER || d->dhcp == DHCP_REQUEST)
            discover(d);                // pas de réponse : on recommence au début
        else if (d->dhcp == DHCP_BOUND || d->dhcp == DHCP_RENEW) {
            // Garder notre adresse : on la redemande au serveur. Au bout de 5 essais
            // sans réponse, on l'abandonne.
            if (d->dhcp == DHCP_RENEW && ++d->dhcp_tries > 5) {
                if (!d->quiet)
                    kprintf("%s: address lost\n", d->name);
                d->address = d->netmask = d->gateway = d->dns = 0;
                arp_forget(d);
                dhcp_start(d);
                continue;
            }
            d->dhcp = DHCP_RENEW;
            random_fill(&d->dhcp_id, sizeof(d->dhcp_id));
            send_message(d, REQUEST);
            schedule(d, 10000);
        }
    }
}
