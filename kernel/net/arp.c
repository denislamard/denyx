// kernel/net/arp.c : trouver l'adresse MAC d'une adresse IP voisine
//
// Pour envoyer un paquet IP à un voisin (ou à la passerelle), il faut l'adresse
// matérielle de sa carte. On la demande à tout le réseau local : « qui a 10.0.2.2 ? »,
// et le bon répond « c'est moi, 52:55:0A:00:02:02 ». On retient la réponse quelques
// minutes. En attendant, le paquet patiente ici.
//
// Un message ARP, après l'en-tête Ethernet (28 octets) :
//   2 + 2 + 1 + 1   matériel 1 (Ethernet), protocole 0x0800 (IPv4), tailles 6 et 4
//   2               1 : une question, 2 : une réponse
//   6 + 4           MAC et IP de l'expéditeur
//   6 + 4           MAC et IP de celui qu'on cherche (MAC inconnue dans une question)
#include "net/net.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"

#define TYPE_ARP     0x0806
#define ENTRIES      64
#define WAITING      4              // paquets qui attendent une réponse
#define KEEP_MS      (5 * 60 * 1000)
#define RETRY_MS     1000
#define TRIES        3
enum { ARP_REQUEST = 1, ARP_REPLY = 2 };

struct waiting_frame {
    uint8_t *data;
    int length;
};

struct entry {
    struct net_device *device;      // 0 : case libre
    uint32_t address;
    uint8_t mac[6];
    int known;
    uint64_t time;                  // de la réponse, ou de la dernière question
    int tries;
    struct waiting_frame waiting[WAITING];
};

static struct entry entries[ENTRIES];

static void drop_waiting(struct entry *e)
{
    for (int i = 0; i < WAITING; i++) {
        kfree(e->waiting[i].data);
        e->waiting[i].data = 0;
    }
}

static void send_arp(struct net_device *d, int operation, const uint8_t to_mac[6],
                     uint32_t to_address)
{
    uint8_t frame[ETHERNET_HEADER + 28];
    uint8_t *p = frame + ETHERNET_HEADER;
    put16(p, 1);
    put16(p + 2, 0x0800);
    p[4] = 6;
    p[5] = 4;
    put16(p + 6, (uint16_t)operation);
    memcpy(p + 8, d->mac, 6);
    put32(p + 14, d->address);
    memcpy(p + 18, operation == ARP_REQUEST ? (const uint8_t[6]){ 0 } : to_mac, 6);
    put32(p + 24, to_address);
    ethernet_send(d, operation == ARP_REQUEST ? broadcast_mac : to_mac, TYPE_ARP, frame,
                  sizeof(frame));
}

static struct entry *find(struct net_device *d, uint32_t address)
{
    for (int i = 0; i < ENTRIES; i++)
        if (entries[i].device == d && entries[i].address == address)
            return &entries[i];
    return 0;
}

// Une case libre, ou la plus ancienne
static struct entry *new_entry(struct net_device *d, uint32_t address)
{
    struct entry *e = &entries[0];
    for (int i = 0; i < ENTRIES; i++) {
        if (!entries[i].device) {
            e = &entries[i];
            break;
        }
        if (entries[i].time < e->time)
            e = &entries[i];
    }
    drop_waiting(e);
    memset(e, 0, sizeof(*e));
    e->device = d;
    e->address = address;
    e->time = net_ticks_ms();
    return e;
}

static void learn(struct entry *e, const uint8_t mac[6])
{
    memcpy(e->mac, mac, 6);
    e->known = 1;
    e->time = net_ticks_ms();
    for (int i = 0; i < WAITING; i++) {
        struct waiting_frame *w = &e->waiting[i];
        if (w->data)
            ethernet_send(e->device, e->mac, 0x0800, w->data, w->length);
    }
    drop_waiting(e);
}

void arp_receive(struct net_device *d, const uint8_t *p, int length)
{
    if (length < 28 || get16(p) != 1 || get16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4)
        return;
    int operation = get16(p + 6);
    uint32_t sender = get32(p + 14), target = get32(p + 24);
    if (!sender)
        return;                     // quelqu'un qui vérifie qu'une adresse est libre
    struct entry *e = find(d, sender);
    int for_us = d->address && target == d->address;
    // On ne retient que ceux qui nous parlent, ou ceux qu'on attendait
    if (e)
        learn(e, p + 8);
    else if (for_us)
        learn(new_entry(d, sender), p + 8);
    if (operation == ARP_REQUEST && for_us)
        send_arp(d, ARP_REPLY, p + 8, sender);
}

int arp_send(struct net_device *d, uint32_t neighbor, uint8_t *frame, int length)
{
    if (d->loopback)
        return ethernet_send(d, broadcast_mac, 0x0800, frame, length);
    struct entry *e = find(d, neighbor);
    if (e && e->known)
        return ethernet_send(d, e->mac, 0x0800, frame, length);
    if (!e) {
        e = new_entry(d, neighbor);
        e->tries = 1;
        send_arp(d, ARP_REQUEST, 0, neighbor);
    }
    // Il attend la réponse ; si la place manque, le plus ancien est perdu
    struct waiting_frame *w = &e->waiting[0];
    for (int i = 0; i < WAITING; i++)
        if (!e->waiting[i].data) {
            w = &e->waiting[i];
            break;
        }
    kfree(w->data);
    w->data = kmalloc((size_t)length);
    if (!w->data)
        return ERROR_NO_MEMORY;
    memcpy(w->data, frame, (size_t)length);
    w->length = length;
    return 0;
}

void arp_forget(struct net_device *d)
{
    for (int i = 0; i < ENTRIES; i++)
        if (entries[i].device == d) {
            drop_waiting(&entries[i]);
            memset(&entries[i], 0, sizeof(entries[i]));
        }
}

void arp_timer(void)
{
    uint64_t now = net_ticks_ms();
    for (int i = 0; i < ENTRIES; i++) {
        struct entry *e = &entries[i];
        if (!e->device)
            continue;
        if (e->known && now - e->time > KEEP_MS) {
            memset(e, 0, sizeof(*e));
        } else if (!e->known && now - e->time >= RETRY_MS) {
            if (e->tries >= TRIES) {        // personne ne répond : on abandonne
                drop_waiting(e);
                memset(e, 0, sizeof(*e));
                continue;
            }
            e->tries++;
            e->time = now;
            send_arp(e->device, ARP_REQUEST, 0, e->address);
        }
    }
}

// « 10.0.2.2 52:55:0a:00:02:02 eth0 »
int arp_describe(char *text, int size)
{
    int n = 0;
    mutex_lock(&net_lock);
    for (int i = 0; i < ENTRIES && n < size - 1; i++) {
        struct entry *e = &entries[i];
        if (!e->device || !e->known)
            continue;
        uint32_t a = e->address;
        n += format_text(text + n, size - n, "%u.%u.%u.%u %02x:%02x:%02x:%02x:%02x:%02x %s\n",
                         a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255, e->mac[0], e->mac[1],
                         e->mac[2], e->mac[3], e->mac[4], e->mac[5], e->device->name);
    }
    mutex_unlock(&net_lock);
    return n;
}
