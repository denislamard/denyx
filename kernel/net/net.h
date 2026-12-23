// kernel/net/net.h : le réseau, vu des pilotes et des protocoles
//
// Les couches, de la carte jusqu'au programme :
//
//   programme      read, write, sendto...           net/socket.c
//   transport      TCP (flot fiable), UDP (messages) net/tcp.c, net/udp.c
//   réseau         IPv4 : d'un ordinateur à l'autre  net/ipv4.c, net/icmp.c (ping)
//   liaison        Ethernet : sur le même câble      net/ethernet.c, net/arp.c
//   pilote         la carte : igb, RNDIS, NCM        drivers/net/, drivers/usb/
//
// Chaque couche ajoute son en-tête devant les données de la couche du dessus.
//
// Les pilotes appellent net_receive pour chaque trame arrivée : elle est mise dans une
// file, et le thread « net » la traite. Tout le travail des protocoles se fait sous un
// seul verrou, net_lock : c'est simple, et bien assez rapide ici.
//
// Dans le noyau, les adresses IPv4 sont des nombres ordinaires : 10.0.2.2 vaut
// 0x0A000202. On ne les met dans l'ordre du réseau qu'en écrivant un paquet, ou en
// répondant à un programme.
#ifndef NET_H
#define NET_H

#include <stddef.h>
#include <stdint.h>

#include "fs/errors.h"
#include "sync/mutex.h"
#include "syscall.h"

#define ETHERNET_HEADER 14
#define MAX_FRAME       1514        // sans le code de contrôle, ajouté par la carte
#define MTU             1500        // le plus gros paquet IP
#define IP_HEADER       20
#define BROADCAST       0xFFFFFFFFu
#define IP(a, b, c, d)  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))

// L'état de DHCP sur une carte, voir dhcp.c
enum dhcp_state { DHCP_OFF, DHCP_DISCOVER, DHCP_REQUEST, DHCP_BOUND, DHCP_RENEW };

struct net_device {
    char name[8];                   // « eth0 » ; « usbnet » reçoit le premier numéro libre
    const char *driver;             // « igb »
    uint8_t mac[6];
    int loopback;                   // « lo » : ce qu'on envoie revient aussitôt
    int link;                       // 1 : le câble (ou le téléphone) est là
    int gone;                       // débranchée : n'envoie plus rien
    int quiet;                      // son adresse n'est pas annoncée à l'écran après le
                                    //     démarrage : une commande s'en charge (wifi)
    // Envoie une trame entière, en-tête Ethernet compris. Appelée sous net_lock ; peut
    // dormir. Renvoie 0 ou une erreur.
    int (*send)(struct net_device *d, const void *frame, int length);
    void *private;                  // au pilote
    // Appelée par le thread « net » quand plus personne ne se sert de la carte
    // débranchée : le pilote peut rendre sa mémoire
    void (*release)(struct net_device *d);

    // Sa configuration
    uint32_t address, netmask, gateway, dns;    // 0 : pas encore
    enum dhcp_state dhcp;
    uint32_t dhcp_id, dhcp_server, dhcp_offer;
    uint64_t dhcp_next;             // battement de la prochaine démarche
    int dhcp_tries;
    uint32_t lease;                 // secondes

    uint64_t received, sent, received_bytes, sent_bytes, dropped;
    struct net_device *next;
};

// ── device.c ──
extern struct mutex net_lock;
extern struct net_device *net_devices;          // la liste, sous net_lock
extern int net_started;                         // après l'affichage du démarrage

void net_init(void);                            // crée lo et le thread « net »
// Ce que disent les pilotes. Le travail est fait plus tard par le thread « net » :
// elles peuvent être appelées par n'importe quel thread, sans attendre net_lock,
// mais pas dans une interruption.
void net_add(struct net_device *d);
void net_remove(struct net_device *d);          // elle a été débranchée
void net_receive(struct net_device *d, const void *frame, int length);     // une trame
void net_link_changed(struct net_device *d, int link);
struct net_device *net_find(const char *name);   // sous net_lock
void net_print(void);                           // les cartes, au démarrage
void net_wait_addresses(uint32_t ms);           // laisse à DHCP le temps de répondre
int net_describe(char *text, int size);         // pour /proc/network

// Attendre sans garder net_lock : on le rend, on dort, on le reprend. Renvoie
// ERROR_INTERRUPTED si un signal arrive, ERROR_TIMED_OUT après `ms` (0 = sans limite).
int net_wait(struct thread_queue *q, uint32_t ms);
void net_wake(struct thread_queue *q);          // sous net_lock

// ── Outils ──
static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline uint32_t swap32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint16_t swap16(uint16_t v) { return __builtin_bswap16(v); }

// La somme de contrôle d'Internet : on additionne des nombres de 16 bits, on replie
// les retenues, et on inverse. Le destinataire refait le calcul, en-tête compris.
uint32_t checksum_add(uint32_t sum, const void *data, size_t length);
uint16_t checksum_end(uint32_t sum);
int net_prefix_length(uint32_t mask);           // 255.255.255.0 donne 24
uint64_t net_ticks_ms(void);                    // millisecondes depuis le démarrage

// ── ethernet.c et arp.c ──
extern const uint8_t broadcast_mac[6];
void ethernet_receive(struct net_device *d, uint8_t *frame, int length);
// `frame` a de la place pour l'en-tête au début, et le paquet est après
int ethernet_send(struct net_device *d, const uint8_t to[6], uint16_t type, uint8_t *frame,
                  int length);
void arp_receive(struct net_device *d, const uint8_t *packet, int length);
// Envoie la trame à cette adresse IP voisine, après avoir demandé sa MAC si besoin
int arp_send(struct net_device *d, uint32_t neighbor, uint8_t *frame, int length);
void arp_forget(struct net_device *d);
void arp_timer(void);
int arp_describe(char *text, int size);

// ── ipv4.c ──
struct ip_packet {
    struct net_device *device;      // par où il est arrivé
    uint32_t source, destination;
    int protocol, ttl;
    const uint8_t *data;            // après l'en-tête IP
    int length;
    const uint8_t *header;          // l'en-tête IP lui-même (pour ICMP)
};
void ipv4_receive(struct net_device *d, const uint8_t *packet, int length);
// Envoie `data` dans un paquet IP. Choisit la carte, et l'adresse de départ si
// `source` vaut 0. Renvoie 0 ou une erreur.
int ipv4_send(uint32_t source, uint32_t destination, int protocol, const void *data, int length);
// La même chose sur une carte donnée, sans chercher la route (DHCP)
int ipv4_send_on(struct net_device *d, uint32_t source, uint32_t destination, int protocol,
                 const void *data, int length);
// La carte et l'adresse de départ pour aller jusque-là, ou 0
struct net_device *ipv4_route(uint32_t destination, uint32_t *source);
int ipv4_is_local(uint32_t address);            // une des nôtres ?
// La somme de contrôle de l'en-tête « imaginaire » de TCP et UDP
uint32_t ipv4_pseudo_header(uint32_t source, uint32_t destination, int protocol, int length);

// ── icmp.c, udp.c, tcp.c, dhcp.c ──
void icmp_receive(const struct ip_packet *p);
void icmp_unreachable(const struct ip_packet *p, int code);     // 3 : port fermé
void udp_receive(const struct ip_packet *p);
void tcp_receive(const struct ip_packet *p);
void tcp_timer(void);
void dhcp_start(struct net_device *d);
void dhcp_stop(struct net_device *d);
void dhcp_receive(struct net_device *d, const uint8_t *data, int length);
void dhcp_timer(void);

#endif
