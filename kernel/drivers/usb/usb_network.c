// kernel/drivers/usb/usb_network.c : les cartes réseau USB
//
// Un téléphone qui partage sa connexion par USB se présente comme une carte réseau.
// Les trames Ethernet passent par deux canaux « par blocs », un par sens, emballées
// selon l'une de trois façons :
//
//   RNDIS     celle de Microsoft, la plus répandue sur Android jusqu'au Pixel 5.
//             Chaque trame a un en-tête de 44 octets. Avant de commencer, on échange
//             des messages par le canal de commande (initialiser, demander l'adresse
//             MAC, choisir les trames à recevoir).
//   CDC-ECM   la norme USB la plus simple : une trame par transfert, telle quelle.
//   CDC-NCM   la norme suivante, celle des Pixel 6 et plus récents : plusieurs
//             trames par transfert, dans un bloc (NTB) qui dit où est chacune.
//
// Chacune a deux interfaces : une de commande (classe 2, ou 0xE0 pour RNDIS) et une de
// données (classe 0x0A) avec les deux canaux. Pour ECM et NCM, les canaux n'existent
// que dans la variante 1 de l'interface de données : il faut la choisir.
//
// Les adaptateurs USB vers Ethernet (prise RJ45) parlent d'abord une langue propre à
// leur puce, qui demanderait un pilote par puce. Beaucoup (Realtek RTL8153 et RTL8156,
// les ASIX récents) proposent aussi ECM ou NCM dans une autre « configuration » : c'est
// celle-là que usb.c choisit, grâce à usb_network_rank.
//
// Le canal d'arrivée est toujours en écoute (xhci_listen_bulk). L'envoi se fait dans le
// thread du contrôleur, le seul à pouvoir s'en servir : usb_run l'y fait exécuter.
#include "drivers/usb/usb_network.h"
#include "drivers/fw_cfg.h"
#include "drivers/usb/xhci.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "net/net.h"

#define RECEIVE_SIZE   16384        // un transfert d'arrivée, au plus
#define RECEIVE_PAGES  (RECEIVE_SIZE / PAGE_SIZE)
enum { IN, OUT };                   // les canaux, dans d->channels
enum { RNDIS, ECM, NCM };
static const char *const protocol_names[] = { "rndis", "ecm", "ncm" };

// Les descripteurs propres aux classes de communication (CDC)
#define DESC_INTERFACE  4
#define DESC_ENDPOINT   5
#define DESC_CDC        0x24
#define CDC_UNION       0x06        // quelle interface porte les données
#define CDC_ETHERNET    0x0F        // le numéro du texte de l'adresse MAC

// Les demandes. 0x21 : de nous vers une interface, propre à la classe.
#define SET_INTERFACE           11
#define SEND_COMMAND            0x00        // RNDIS : un message
#define GET_RESPONSE            0x01        // RNDIS : sa réponse
#define SET_PACKET_FILTER       0x43
#define GET_NTB_PARAMETERS      0x80
#define SET_NTB_INPUT_SIZE      0x86

// RNDIS
#define RNDIS_PACKET            0x00000001u
#define RNDIS_INITIALIZE        0x00000002u
#define RNDIS_QUERY             0x00000004u
#define RNDIS_SET               0x00000005u
#define RNDIS_KEEPALIVE         0x00000008u
#define RNDIS_DONE              0x80000000u // ajouté au type dans les réponses
#define RNDIS_HEADER            44
#define OID_PERMANENT_ADDRESS   0x01010101u
#define OID_PACKET_FILTER       0x0001010Eu
#define FILTER_DIRECTED         0x01u       // pour nous
#define FILTER_MULTICAST        0x02u
#define FILTER_BROADCAST        0x08u       // pour tout le monde

// NCM : un bloc commence par un en-tête « NCMH », puis une table « NCM0 »
#define NTH_SIGNATURE           0x484D434Eu
#define NDP_SIGNATURE           0x304D434Eu
#define NTH_SIZE                12
#define NDP_SIZE                16          // une trame, puis la fin de la table

struct usb_network {
    struct net_device net;
    struct xhci *controller;
    struct usb_device *device;      // 0 : débranchée
    int protocol;
    int control_interface, data_interface, data_alternate;
    int mac_string;                 // ECM et NCM : le texte qui donne l'adresse MAC
    uint32_t request_id;            // RNDIS : numéro du prochain message
    int out_divisor, out_remainder; // NCM : où placer une trame dans un bloc
    int out_alignment;              // NCM : où placer la table
    uint16_t sequence;              // NCM : numéro du prochain bloc
    uint8_t *receive, *send;        // tampons du contrôleur
    int started;
};

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

// ── Reconnaître ──
static int protocol_of(const uint8_t *p)
{
    int class = p[5], subclass = p[6], protocol = p[7];
    if ((class == 0xE0 && subclass == 1 && protocol == 3)       // RNDIS sans fil (Android)
        || (class == 2 && subclass == 2 && protocol == 0xFF))   // RNDIS « modem »
        return RNDIS;
    if (class == 2 && subclass == 6)
        return ECM;
    if (class == 2 && subclass == 0x0D)
        return NCM;
    return -1;
}

// Ce qu'on trouve dans une configuration
struct found {
    int protocol, control, data, alternate, mac_string;
    struct usb_channel channels[2];
};

// Cherche une carte réseau dans cette configuration. Renvoie 1 si elle y est.
static int find_network(const uint8_t *config, int length, struct found *f)
{
    int in_data = 0;                // dans une interface de données qui nous intéresse
    memset(f, 0, sizeof(*f));
    f->protocol = f->control = f->data = f->alternate = -1;
    for (int at = 0; at + 2 <= length && config[at] >= 2; at += config[at]) {
        const uint8_t *p = config + at;
        if (at + p[0] > length)
            break;
        if (p[1] == DESC_INTERFACE && p[0] >= 9) {
            if (f->protocol >= 0 && f->channels[IN].endpoint && f->channels[OUT].endpoint)
                break;              // trouvé
            in_data = 0;
            int found = protocol_of(p);
            if (f->protocol < 0 && found >= 0) {
                f->protocol = found;
                f->control = p[2];
            } else if (f->protocol >= 0 && p[5] == 0x0A && (f->data < 0 || p[2] == f->data)) {
                // La variante qui a les deux canaux est la bonne
                in_data = 1;
                f->data = p[2];
                f->alternate = p[3];
                memset(f->channels, 0, sizeof(f->channels));
            }
        } else if (p[1] == DESC_CDC && p[0] >= 5 && f->protocol >= 0 && !in_data) {
            if (p[2] == CDC_UNION)
                f->data = p[4];
            else if (p[2] == CDC_ETHERNET && p[0] >= 13)
                f->mac_string = p[3];
        } else if (p[1] == DESC_ENDPOINT && p[0] >= 7 && in_data && (p[3] & 3) == CHANNEL_BULK) {
            int in = p[2] >> 7, size = p[4] | p[5] << 8;
            f->channels[in ? IN : OUT] = (struct usb_channel){
                .endpoint = p[2] & 15, .in = in, .type = CHANNEL_BULK,
                .packet_size = size & 0x7FF,
            };
        }
    }
    return f->protocol >= 0 && f->channels[IN].endpoint && f->channels[OUT].endpoint;
}

// Quand un périphérique propose plusieurs façons, dans plusieurs configurations : ECM
// d'abord, la plus simple, puis NCM, puis RNDIS. Pour essayer chacune sous QEMU, dont
// la carte USB propose RNDIS et ECM : -fw_cfg name=opt/denyx/usbnet,string=rndis fait
// préférer celle qu'on nomme.
int usb_network_rank(const uint8_t *config, int length)
{
    static const int ranks[] = { [ECM] = 3, [NCM] = 2, [RNDIS] = 1 };
    static int wanted = -2;         // -2 : pas encore lu ; -1 : aucune préférence
    struct found f;
    if (wanted == -2) {
        char name[8];
        wanted = -1;
        if (fw_cfg_read("opt/denyx/usbnet", name, sizeof(name)))
            for (int i = 0; i < 3; i++)
                if (string_equal(name, protocol_names[i]))
                    wanted = i;
    }
    if (!find_network(config, length, &f))
        return 0;
    return f.protocol == wanted ? 4 : ranks[f.protocol];
}

int usb_network_match(struct usb_device *d, const uint8_t *config, int length)
{
    struct found f;
    if (!find_network(config, length, &f))
        return 0;
    struct usb_network *n = kmalloc(sizeof(*n));
    if (!n)
        return 0;
    memset(n, 0, sizeof(*n));
    n->protocol = f.protocol;
    n->control_interface = f.control;
    n->data_interface = f.data;
    n->data_alternate = f.alternate;
    n->mac_string = f.mac_string;
    n->controller = d->controller;
    n->device = d;
    d->network = n;
    d->kind = USB_NETWORK;
    d->channels[IN] = f.channels[IN];
    d->channels[OUT] = f.channels[OUT];
    d->channel_count = 2;
    return 1;
}

const char *usb_network_name(const struct usb_device *d)
{
    return d->network ? protocol_names[d->network->protocol] : "network";
}

// ── RNDIS : les messages de commande ──
// Envoie un message (déjà dans d->data), puis attend sa réponse, qui arrive dans
// d->data. Renvoie sa taille, ou 0.
static int rndis_exchange(struct usb_network *n, int length)
{
    struct usb_device *d = n->device;
    uint32_t type = get_le32(d->data), id = get_le32(d->data + 8);
    if (usb_request(d, 0x21, SEND_COMMAND, 0, (uint16_t)n->control_interface, (uint16_t)length) < 0)
        return 0;
    // La réponse n'est pas toujours prête : on redemande, pendant 2 secondes au plus
    for (int attempt = 0; attempt < 100; attempt++) {
        int got = usb_request(d, 0xA1, GET_RESPONSE, 0, (uint16_t)n->control_interface,
                              USB_DATA_SIZE);
        if (got >= 16 && get_le32(d->data) == (type | RNDIS_DONE) && get_le32(d->data + 8) == id)
            return get_le32(d->data + 12) == 0 ? got : 0;   // l'état : 0 = réussi
        thread_sleep_ms(20);
    }
    return 0;
}

static void rndis_start_message(struct usb_network *n, uint32_t type, int length)
{
    uint8_t *m = n->device->data;
    memset(m, 0, (size_t)length);
    put_le32(m, type);
    put_le32(m + 4, (uint32_t)length);
    put_le32(m + 8, ++n->request_id);
}

static const char *rndis_start(struct usb_network *n)
{
    uint8_t *m = n->device->data;
    rndis_start_message(n, RNDIS_INITIALIZE, 24);
    put_le32(m + 12, 1);                    // version 1.0
    put_le32(m + 20, RECEIVE_SIZE);         // ce qu'on accepte d'un seul coup
    if (!rndis_exchange(n, 24))
        return "does not answer RNDIS";

    // Une question a la place de sa réponse, vide, à la suite (comme le fait Linux,
    // certains l'exigent)
    rndis_start_message(n, RNDIS_QUERY, 28 + 48);
    put_le32(m + 12, OID_PERMANENT_ADDRESS);
    put_le32(m + 16, 48);
    put_le32(m + 20, 20);                   // où est cette place : à partir de l'octet 8
    int got = rndis_exchange(n, 28 + 48);
    uint32_t size = got ? get_le32(m + 16) : 0, at = got ? get_le32(m + 20) + 8 : 0;
    if (size < 6 || at + 6 > (uint32_t)got)
        return "does not give its address";
    memcpy(n->net.mac, m + at, 6);

    rndis_start_message(n, RNDIS_SET, 32);
    put_le32(m + 12, OID_PACKET_FILTER);
    put_le32(m + 16, 4);
    put_le32(m + 20, 20);
    put_le32(m + 28, FILTER_DIRECTED | FILTER_MULTICAST | FILTER_BROADCAST);
    if (!rndis_exchange(n, 32))
        return "refuses to send packets";
    return 0;
}

// ── ECM et NCM ──
static int hex_digit(uint32_t c)
{
    return c >= '0' && c <= '9' ? (int)c - '0' : c >= 'A' && c <= 'F' ? (int)c - 'A' + 10
         : c >= 'a' && c <= 'f' ? (int)c - 'a' + 10 : -1;
}

// L'adresse MAC est un texte de 12 chiffres hexadécimaux, en UTF-16
static int read_mac(struct usb_network *n)
{
    struct usb_device *d = n->device;
    if (!n->mac_string || usb_request(d, 0x80, 6, (uint16_t)(3 << 8), 0, 255) < 4)
        return 0;
    int language = d->data[2] | d->data[3] << 8;
    int got = usb_request(d, 0x80, 6, (uint16_t)(3 << 8 | n->mac_string), (uint16_t)language, 255);
    if (got < 2 + 24)
        return 0;
    for (int i = 0; i < 12; i++) {
        int v = hex_digit(d->data[2 + 2 * i]);
        if (v < 0)
            return 0;
        n->net.mac[i / 2] = (uint8_t)(n->net.mac[i / 2] << 4 | v);
    }
    return 1;
}

static const char *cdc_start(struct usb_network *n)
{
    struct usb_device *d = n->device;
    if (!read_mac(n))
        return "does not give its address";
    if (n->protocol == NCM) {
        // Comment il veut ses blocs, et la taille de ceux qu'il nous envoie
        if (usb_request(d, 0xA1, GET_NTB_PARAMETERS, 0, (uint16_t)n->control_interface, 28) < 28)
            return "does not describe its blocks";
        uint32_t in_max = get_le32(d->data + 4);
        n->out_divisor = get_le16(d->data + 20);
        n->out_remainder = get_le16(d->data + 22);
        n->out_alignment = get_le16(d->data + 24);
        if (n->out_alignment < 4 || n->out_alignment > 64)
            n->out_alignment = 4;
        if (n->out_divisor < 4 || n->out_divisor > 256)
            n->out_divisor = 4;
        n->out_remainder %= n->out_divisor;
        if (in_max > RECEIVE_SIZE) {
            put_le32(d->data, RECEIVE_SIZE);
            if (usb_request(d, 0x21, SET_NTB_INPUT_SIZE, 0, (uint16_t)n->control_interface, 4) < 0)
                return "refuses our block size";
        }
    }
    // La variante de l'interface de données qui a les canaux
    if (n->data_alternate
        && usb_request(d, 0x01, SET_INTERFACE, (uint16_t)n->data_alternate,
                       (uint16_t)n->data_interface, 0) < 0)
        return "refuses to start its data interface";
    // Pas grave s'il refuse : par défaut, il envoie déjà ce qu'il faut
    usb_request(d, 0x21, SET_PACKET_FILTER, 0x0E, (uint16_t)n->control_interface, 0);
    return 0;
}

// ── L'arrivée ──
static void listen(struct usb_network *n)
{
    xhci_listen_bulk(n->device, IN, virt_to_phys(n->receive), RECEIVE_SIZE);
}

static void receive_rndis(struct usb_network *n, const uint8_t *p, int length)
{
    for (int at = 0; at + 8 <= length;) {
        uint32_t type = get_le32(p + at), size = get_le32(p + at + 4);
        if (size < 8 || at + (int)size > length)
            break;
        if (type == RNDIS_PACKET && size >= RNDIS_HEADER) {
            uint32_t offset = get_le32(p + at + 8) + 8, data = get_le32(p + at + 12);
            if (offset + data <= size)
                net_receive(&n->net, p + at + offset, (int)data);
        }
        at += (int)size;
    }
}

static void receive_ncm(struct usb_network *n, const uint8_t *p, int length)
{
    if (length < NTH_SIZE || get_le32(p) != NTH_SIGNATURE)
        return;
    int ndp = get_le16(p + 10);
    for (int tables = 0; ndp && tables < 8; tables++) {
        if (ndp + 8 > length || get_le32(p + ndp) != NDP_SIGNATURE)
            return;
        int end = ndp + get_le16(p + ndp + 4);
        for (int at = ndp + 8; at + 4 <= end && at + 4 <= length; at += 4) {
            int start = get_le16(p + at), size = get_le16(p + at + 2);
            if (!start || !size)
                break;
            if (start + size <= length)
                net_receive(&n->net, p + start, size);
        }
        ndp = get_le16(p + ndp + 6);
    }
}

void usb_network_receive(struct usb_device *d, int length)
{
    struct usb_network *n = d->network;
    if (!n || !n->started || length < 0)
        return;
    if (n->protocol == RNDIS)
        receive_rndis(n, n->receive, length);
    else if (n->protocol == NCM)
        receive_ncm(n, n->receive, length);
    else
        net_receive(&n->net, n->receive, length);
    listen(n);
}

void usb_network_restart(struct usb_device *d)
{
    struct usb_network *n = d->network;
    if (!n || !n->started)
        return;
    if (++d->channel_errors > 5) {
        d->problem = "its channel stopped working";
        return;
    }
    usb_clear_halt(d, IN);
    listen(n);
}

// ── L'envoi ──
struct sending {
    struct usb_network *network;
    const uint8_t *frame;
    int length, result;
};

static void send_on_controller(void *argument)
{
    struct sending *s = argument;
    struct usb_network *n = s->network;
    struct usb_device *d = n->device;
    if (!d) {
        s->result = ERROR_NO_DEVICE;
        return;
    }
    uint8_t *m = n->send;
    int total;
    if (n->protocol == RNDIS) {
        memset(m, 0, RNDIS_HEADER);
        put_le32(m, RNDIS_PACKET);
        put_le32(m + 4, (uint32_t)(RNDIS_HEADER + s->length));
        put_le32(m + 8, RNDIS_HEADER - 8);  // la trame, à partir de l'octet 8
        put_le32(m + 12, (uint32_t)s->length);
        memcpy(m + RNDIS_HEADER, s->frame, (size_t)s->length);
        total = RNDIS_HEADER + s->length;
    } else if (n->protocol == NCM) {
        int table = NTH_SIZE, at;
        while (table % n->out_alignment)
            table++;
        at = table + NDP_SIZE;
        while (at % n->out_divisor != n->out_remainder)
            at++;
        total = at + s->length;
        memset(m, 0, (size_t)at);
        put_le32(m, NTH_SIGNATURE);
        put_le16(m + 4, NTH_SIZE);
        put_le16(m + 6, n->sequence++);
        put_le16(m + 8, (uint16_t)total);
        put_le16(m + 10, (uint16_t)table);
        put_le32(m + table, NDP_SIGNATURE);
        put_le16(m + table + 4, NDP_SIZE);
        put_le16(m + table + 8, (uint16_t)at);
        put_le16(m + table + 10, (uint16_t)s->length);
        memcpy(m + at, s->frame, (size_t)s->length);
    } else {
        memcpy(m, s->frame, (size_t)s->length);
        total = s->length;
    }
    uint64_t address = virt_to_phys(m);
    int sent = usb_bulk(d, OUT, address, (uint32_t)total);
    // Un transfert qui remplit exactement ses paquets n'a pas de fin visible : un
    // paquet vide la marque
    if (sent == total && total % d->channels[OUT].packet_size == 0)
        usb_bulk(d, OUT, address, 0);
    if (sent < 0 && d->transfer_code == CODE_STALL)
        usb_clear_halt(d, OUT);
    s->result = sent == total ? 0 : ERROR_IO;
}

static int send(struct net_device *net, const void *frame, int length)
{
    struct usb_network *n = net->private;
    struct sending s = { .network = n, .frame = frame, .length = length };
    if (length > MAX_FRAME)
        return ERROR_MESSAGE_TOO_BIG;
    usb_run(n->controller, send_on_controller, &s);
    return s.result;
}

// ── Le début et la fin ──
static void release(struct net_device *net)
{
    struct usb_network *n = net->private;
    if (n->receive)
        pmm_free(virt_to_phys(n->receive), RECEIVE_PAGES);
    if (n->send)
        pmm_free(virt_to_phys(n->send), 1);
    kfree(n);
}

// Le tampon d'arrivée ne doit pas passer une limite de 64 Ko : on recommence
// jusqu'à en avoir un bon, puis on rend les autres
static uint8_t *receive_buffer(void)
{
    uint64_t rejected[8], good = 0;
    int count = 0;
    while (!good && count < 8) {
        uint64_t p = pmm_alloc(RECEIVE_PAGES);
        if (!p)
            break;
        if ((p & 0xFFFF) + RECEIVE_SIZE <= 0x10000)
            good = p;
        else
            rejected[count++] = p;
    }
    while (count)
        pmm_free(rejected[--count], RECEIVE_PAGES);
    return good ? phys_to_virt(good) : 0;
}

void usb_network_start(struct usb_device *d)
{
    struct usb_network *n = d->network;
    uint64_t page = pmm_alloc(1);
    n->send = page ? phys_to_virt(page) : 0;
    n->receive = receive_buffer();
    const char *problem = !n->send || !n->receive ? "out of memory"
                        : n->protocol == RNDIS ? rndis_start(n) : cdc_start(n);
    if (problem) {
        d->problem = problem;
        d->problem_code = d->transfer_code;
        return;
    }
    format_text(n->net.name, sizeof(n->net.name), "usbnet");
    n->net.driver = protocol_names[n->protocol];
    n->net.send = send;
    n->net.private = n;
    n->net.release = release;
    n->net.link = 1;
    n->started = 1;
    listen(n);
    net_add(&n->net);
}

void usb_network_stop(struct usb_device *d)
{
    struct usb_network *n = d->network;
    if (!n)
        return;
    d->network = 0;
    n->device = 0;
    if (n->started)
        net_remove(&n->net);        // le thread « net » appellera release
    else
        release(&n->net);
}
