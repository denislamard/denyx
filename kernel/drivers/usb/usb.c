// kernel/drivers/usb/usb.c : reconnaître ce qui est branché
//
// Quand un périphérique apparaît sur un port :
//   1. remettre le port à zéro, ce qui donne sa vitesse
//   2. lui faire donner une adresse par le contrôleur
//   3. lui demander ses « descripteurs » : qui il est, ce qu'il sait faire
//   4. si c'est un clavier ou un hub, ouvrir le canal par où il nous prévient
// Un hub a lui-même des ports, et on recommence sur chacun.
//
// Un hub USB 3 est en réalité deux hubs dans le même boîtier, que le contrôleur voit
// sur deux ports : un hub USB 2 (480 Mbit/s) et un hub USB 3 (5 Gbit/s ou plus). Ce
// qu'on branche dessus apparaît sous l'un ou sous l'autre, selon sa vitesse, jamais
// sous les deux. Il faut donc s'occuper des deux, et le hub USB 3 parle un peu
// autrement : voir is_super.
//
// Au démarrage, ce travail est fait par le thread « main ». Ensuite, chaque
// contrôleur a son thread, qui dort jusqu'au prochain événement.
#include "drivers/usb/usb.h"
#include "arch/x86_64/timer.h"
#include "drivers/iommu.h"
#include "drivers/usb/xhci.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "sync/mutex.h"

#define CLASS_USB       0x0C03          // classe PCI des contrôleurs USB
#define INTERFACE_XHCI  0x30
#define MAX_CONTROLLERS 8
#define VECTOR_USB      (VECTOR_IRQ + 16)       // un numéro par contrôleur
#define MAX_LEVEL       5               // hubs à la suite, limite de l'USB
#define MAX_HUB_PORTS   15
#define MAX_CONFIGURATIONS 8

// Demandes, voir le chapitre 9 de la norme USB 2. Type 0x80 : le périphérique
// répond ; 0x20 : propre à sa classe ; 1 : pour une interface ; 3 : pour un port.
#define GET_STATUS      0
#define CLEAR_FEATURE   1
#define SET_FEATURE     3
#define GET_DESCRIPTOR  6
#define SET_CONFIGURATION 9
#define HID_SET_IDLE    10
#define HID_SET_PROTOCOL 11
#define HUB_SET_DEPTH   12              // USB 3 : dire au hub à quel étage il est

enum { DESC_DEVICE = 1, DESC_CONFIGURATION = 2, DESC_STRING = 3, DESC_INTERFACE = 4,
       DESC_ENDPOINT = 5, DESC_HUB = 0x29, DESC_SUPER_HUB = 0x2A, DESC_COMPANION = 0x30 };
enum { CLASS_HID = 3, CLASS_STORAGE = 8, CLASS_HUB = 9 };

// Les ports d'un hub
#define HUB_CONNECTED   (1u << 0)
#define HUB_ENABLED     (1u << 1)
#define HUB_RESET       (1u << 4)
#define HUB_LOW_SPEED   (1u << 9)
#define HUB_HIGH_SPEED  (1u << 10)
#define FEATURE_RESET   4
#define FEATURE_POWER   8
#define FEATURE_CHANGES 16              // de 16 à 20 : ce qui a changé
// Les ports d'un hub USB 3. L'état du lien (bits 5 à 8) dit où en est la liaison avec
// le périphérique. Deux valeurs sont des pannes, dont on ne sort que par une remise à
// zéro « à chaud » (warm reset), plus longue, qui refait toute la liaison.
#define SUPER_LINK(v)   ((v) >> 5 & 15)
#define LINK_INACTIVE   6
#define LINK_COMPLIANCE 10
#define FEATURE_WARM_RESET 28

static struct xhci *controllers[MAX_CONTROLLERS];
static struct mutex locks[MAX_CONTROLLERS];     // pris par qui se sert du contrôleur
static int controller_count, old_controllers;

static void check_port(struct xhci *c, struct usb_device *hub, int port);

// ── Les ports, du contrôleur ou d'un hub ──
// Un hub USB 3 ? Ses demandes ont les mêmes noms que celles d'un hub USB 2, mais
// certains numéros et certains bits changent.
static int is_super(const struct usb_device *hub)
{
    return hub->speed >= SPEED_SUPER;
}

static struct usb_port *port_of(struct xhci *c, struct usb_device *hub, int port)
{
    return hub ? &hub->ports[port] : &c->ports[port];
}

// L'état du port d'un hub, ce qui a changé dans les 16 bits du haut
static uint32_t hub_port_status(struct usb_device *hub, int port)
{
    if (usb_request(hub, 0xA3, GET_STATUS, 0, (uint16_t)port, 4) != 4)
        return 0;
    return *(uint32_t *)hub->data;
}

static int port_connected(struct xhci *c, struct usb_device *hub, int port)
{
    return hub ? (hub_port_status(hub, port) & HUB_CONNECTED) != 0
               : xhci_port_connected(c, port);
}

static int port_enabled(struct xhci *c, struct usb_device *hub, int port)
{
    return hub ? (hub_port_status(hub, port) & HUB_ENABLED) != 0
               : xhci_port_enabled(c, port);
}

// Oublie ce qui a changé sur un port. Renvoie 1 si c'était un branchement.
static int port_take_change(struct xhci *c, struct usb_device *hub, int port)
{
    if (!hub)
        return xhci_port_take_change(c, port);
    // Le numéro à effacer pour chaque bit de ce qui a changé. USB 2 : branchement,
    // activation, veille, surintensité, remise à zéro. USB 3 : branchement,
    // surintensité, remise à zéro, remise à zéro à chaud, état du lien, lien refusé.
    static const uint8_t features[2][8] = {
        { 16, 17, 18, 19, 20, 0, 0, 0 },
        { 16, 0, 0, 19, 20, 29, 25, 26 },
    };
    uint32_t changes = hub_port_status(hub, port) >> 16;
    for (int i = 0; i < 8; i++) {
        int feature = features[is_super(hub)][i];
        if (feature && changes >> i & 1)
            usb_request(hub, 0x23, CLEAR_FEATURE, (uint16_t)feature, (uint16_t)port, 0);
    }
    return changes & 1;
}

// Renvoie la vitesse du périphérique, ou 0
static int port_reset(struct xhci *c, struct usb_device *hub, int port)
{
    if (!hub)
        return xhci_port_reset(c, port);
    uint32_t v = hub_port_status(hub, port);
    // USB 3 : d'abord la remise à zéro ordinaire, sauf si le lien est en panne. Si le
    // port ne s'active pas, on recommence une fois, à chaud.
    int super = is_super(hub);
    int warm = super && (SUPER_LINK(v) == LINK_INACTIVE || SUPER_LINK(v) == LINK_COMPLIANCE);
    for (int attempt = 0; attempt < (super ? 2 : 1); attempt++, warm = 1) {
        usb_request(hub, 0x23, SET_FEATURE, warm ? FEATURE_WARM_RESET : FEATURE_RESET,
                    (uint16_t)port, 0);
        for (int ms = 0; ms < (warm ? 1000 : 500); ms += 20) {
            thread_sleep_ms(20);
            v = hub_port_status(hub, port);
            if (!(v & HUB_RESET) && v & HUB_ENABLED)
                break;
        }
        thread_sleep_ms(10);
        port_take_change(c, hub, port);
        if (v & HUB_ENABLED || !(v & HUB_CONNECTED) || warm)
            break;
    }
    if (!(v & HUB_ENABLED))
        return 0;
    // Sur un hub USB 3, les bits de vitesse ont un autre sens : tout y est en USB 3
    if (super)
        return SPEED_SUPER;
    return v & HUB_LOW_SPEED ? SPEED_LOW : v & HUB_HIGH_SPEED ? SPEED_HIGH : SPEED_FULL;
}

// ── Les descripteurs ──
static int get_descriptor(struct usb_device *d, int type, int n, int language, int length)
{
    return usb_request(d, 0x80, GET_DESCRIPTOR, (uint16_t)(type << 8 | n),
                       (uint16_t)language, (uint16_t)length);
}

// Le nom donné par le fabricant, en UTF-16. On ne garde que l'ASCII.
static void read_name(struct usb_device *d, int n)
{
    if (!n || get_descriptor(d, DESC_STRING, 0, 0, 255) < 4)
        return;
    int language = d->data[2] | d->data[3] << 8;
    int length = get_descriptor(d, DESC_STRING, n, language, 255), at = 0;
    if (length > d->data[0])
        length = d->data[0];
    for (int i = 2; i + 1 < length && at < (int)sizeof(d->name) - 1; i += 2) {
        uint32_t c = d->data[i] | (uint32_t)d->data[i + 1] << 8;
        d->name[at++] = c >= ' ' && c < 127 ? (char)c : '?';
    }
    while (at > 0 && d->name[at - 1] == ' ')
        at--;
    d->name[at] = 0;
}

// L'intervalle entre deux lectures, sous la forme 2^n x 0.125 ms
static int channel_interval(int speed, int value)
{
    if (speed >= SPEED_HIGH)            // déjà sous cette forme, à partir de 1
        return value < 1 ? 0 : value > 16 ? 15 : value - 1;
    int n = 3;                          // sinon en millisecondes
    while (n < 10 && 2 << n <= value * 8)
        n++;
    return n;
}

// Ce qu'on sait faire d'une interface, d'après sa classe
static enum usb_kind interface_kind(const uint8_t *p)
{
    int class = p[5], subclass = p[6], protocol = p[7];
    if (p[3] != 0)                      // une variante, qu'il faudrait choisir
        return USB_OTHER;
    if (class == CLASS_HUB)
        return USB_HUB;
    // Un clavier qui sait envoyer les rapports simples prévus pour les firmwares
    if (class == CLASS_HID && subclass == 1 && protocol == 1)
        return USB_KEYBOARD;
    // Commandes SCSI, protocole « Bulk-Only »
    if (class == CLASS_STORAGE && subclass == 6 && protocol == 0x50)
        return USB_STORAGE;
    return USB_OTHER;
}

static void add_channel(struct usb_device *d, const uint8_t *p)
{
    int in = p[2] >> 7, type = p[3] & 3, size = p[4] | p[5] << 8;
    // Un clavier ou un hub : un canal d'arrivée. Un disque : un par sens, celui
    // d'arrivée rangé en premier.
    int wanted = d->kind == USB_STORAGE ? CHANNEL_BULK : CHANNEL_INTERRUPT;
    int place = d->kind == USB_STORAGE && !in;
    if (type != wanted || (wanted == CHANNEL_INTERRUPT && !in) || d->channels[place].endpoint)
        return;
    d->channels[place] = (struct usb_channel){
        .endpoint = p[2] & 15, .in = in, .type = type, .packet_size = size & 0x7FF,
        .burst = d->speed == SPEED_HIGH ? size >> 11 & 3 : 0,
        .interval = type == CHANNEL_INTERRUPT ? channel_interval(d->speed, p[6]) : 0,
    };
    d->channel_count++;
}

// Parcourt la configuration : des interfaces, suivies chacune de leurs canaux.
// Garde la première dont on sait se servir. Renvoie son numéro, ou -1.
static int choose_interface(struct usb_device *d, const uint8_t *config, int length)
{
    int interface = -1;
    const uint8_t *channel = 0;
    for (int at = 0; at + 2 <= length && config[at] >= 2; at += config[at]) {
        const uint8_t *p = config + at;
        if (at + p[0] > length)
            break;
        if (p[1] == DESC_INTERFACE && p[0] >= 9) {
            if (interface >= 0)         // la suite concerne une autre interface
                break;
            if (!d->class)
                d->class = p[5];
            d->kind = interface_kind(p);
            if (d->kind != USB_OTHER)
                interface = p[2];
        } else if (p[1] == DESC_ENDPOINT && p[0] >= 7 && interface >= 0) {
            add_channel(d, p);
            channel = p;
        } else if (p[1] == DESC_COMPANION && p[0] >= 6 && channel)
            // USB 3 : combien de paquets d'affilée
            for (int i = 0; i < 2; i++)
                if (d->channels[i].endpoint == (channel[2] & 15)
                    && d->channels[i].in == channel[2] >> 7)
                    d->channels[i].burst = p[2] & 15;
    }
    if (d->channel_count == (d->kind == USB_STORAGE ? 2 : 1))
        return interface;
    d->kind = USB_OTHER;
    d->channel_count = 0;
    memset(d->channels, 0, sizeof(d->channels));
    return -1;
}

// ── Claviers et hubs ──
static int device_problem(struct usb_device *d, const char *problem, int code)
{
    d->problem = problem;
    d->problem_code = code;
    return 0;
}

static int open_channels(struct usb_device *d)
{
    int code = xhci_configure(d);
    if (code != CODE_SUCCESS) {
        return device_problem(d, "the controller refuses its channels", code);
    }
    return 1;
}

static void start_keyboard(struct usb_device *d, int interface)
{
    if (!open_channels(d))
        return;
    // Rapports simples, et seulement quand une touche change. Certains claviers
    // refusent ces demandes parce qu'ils font déjà ainsi.
    usb_request(d, 0x21, HID_SET_PROTOCOL, 0, (uint16_t)interface, 0);
    usb_request(d, 0x21, HID_SET_IDLE, 0, (uint16_t)interface, 0);
    xhci_listen(d);
}

static void start_storage(struct usb_device *d, int interface)
{
    if (open_channels(d))
        usb_storage_start(d, interface);
}

static void start_network(struct usb_device *d)
{
    if (open_channels(d))
        usb_network_start(d);
}

// Le nombre de ports où quelque chose est branché
static int connected_ports(struct usb_device *hub)
{
    int n = 0;
    for (int p = 1; p <= hub->port_count; p++)
        n += (hub_port_status(hub, p) & HUB_CONNECTED) != 0;
    return n;
}

static void start_hub(struct usb_device *d)
{
    int super = is_super(d);
    // Un hub USB 3 doit savoir combien de hubs le séparent du contrôleur, pour lire
    // dans les paquets le numéro de port qui le concerne. Certains s'en passent.
    if (super)
        usb_request(d, 0x20, HUB_SET_DEPTH, (uint16_t)d->level, 0, 0);
    // Sa description n'a pas le même numéro ni la même taille en USB 3, mais le
    // début est pareil : le nombre de ports, puis le temps qu'ils mettent à s'allumer
    if (usb_request(d, 0xA0, GET_DESCRIPTOR, (super ? DESC_SUPER_HUB : DESC_HUB) << 8, 0,
                    super ? 12 : 9) < 7) {
        device_problem(d, "does not describe its ports", d->transfer_code);
        return;
    }
    int count = d->data[2], power_ms = d->data[5] * 2;
    d->think_time = super ? 0 : d->data[3] >> 5 & 3;
    d->port_count = count > MAX_HUB_PORTS ? MAX_HUB_PORTS : count;
    size_t size = (size_t)(d->port_count + 1) * sizeof(*d->ports);
    d->ports = kmalloc(size);
    if (!d->ports) {
        d->port_count = 0;
        device_problem(d, "out of memory", 0);
        return;
    }
    memset(d->ports, 0, size);
    if (!open_channels(d)) {
        d->port_count = 0;
        return;
    }
    for (int p = 1; p <= d->port_count; p++)
        usb_request(d, 0x23, SET_FEATURE, FEATURE_POWER, (uint16_t)p, 0);
    thread_sleep_ms((uint32_t)power_ms + 150);
    // En USB 3, la liaison avec chaque périphérique met un moment à s'établir : on
    // attend que plus rien ne bouge depuis 200 ms, pendant 1 s au plus. Ce qui
    // arrive plus tard est vu quand même, comme un branchement.
    if (super)
        for (int ms = 0, quiet = 0, before = 0; ms < 1000 && quiet < 200; ms += 50, quiet += 50) {
            thread_sleep_ms(50);
            int now = connected_ports(d);
            if (now != before)
                quiet = 0;
            before = now;
        }
    xhci_listen(d);
    for (int p = 1; p <= d->port_count; p++)
        check_port(d->controller, d, p);
}

// Appelée par xhci.c, pendant qu'il traite les événements : ne rien demander au
// contrôleur ici, seulement noter
void usb_receive(struct usb_device *d, int length)
{
    if (d->kind == USB_KEYBOARD)
        usb_keyboard_receive(&d->keyboard, d->channel_data, length);
    else                                // un hub : un bit par port qui a changé
        for (int p = 1; p <= d->port_count && p / 8 < length; p++)
            if (d->channel_data[p / 8] >> (p % 8) & 1)
                d->ports[p].changed = 1;
}

// ── Arrivées et départs ──
static void remove_device(struct usb_device *d)
{
    for (int p = 1; p <= d->port_count; p++)
        if (d->ports[p].device)
            remove_device(d->ports[p].device);
    usb_storage_stop(d);
    usb_network_stop(d);
    xhci_forget_device(d);
    if (d->kind == USB_KEYBOARD)
        usb_keyboard_release(&d->keyboard);
    kfree(d->ports);
    kfree(d);
}

static int add_failed(struct usb_port *place, const char *problem, int code)
{
    place->problem = problem;
    place->code = code;
    return 0;
}

// Lit la configuration numéro n dans d->data. Renvoie sa taille, ou -1.
static int read_configuration(struct usb_device *d, int n)
{
    if (get_descriptor(d, DESC_CONFIGURATION, n, 0, 9) != 9)
        return -1;
    int total = d->data[2] | d->data[3] << 8;
    return get_descriptor(d, DESC_CONFIGURATION, n, 0,
                          total > USB_DATA_SIZE ? USB_DATA_SIZE : total);
}

// Un essai pour reconnaître ce qui est sur ce port
static int add_device(struct xhci *c, struct usb_device *hub, int port)
{
    struct usb_port *place = port_of(c, hub, port);
    int speed = port_reset(c, hub, port);
    if (!speed)
        return add_failed(place, "the port does not start", 0);

    struct usb_device *d = kmalloc(sizeof(*d));
    if (!d)
        return add_failed(place, "out of memory", 0);
    memset(d, 0, sizeof(*d));
    d->controller = c;
    d->hub = hub;
    d->port = port;
    d->speed = speed;
    d->root_port = port;
    if (hub) {
        d->root_port = hub->root_port;
        d->level = hub->level + 1;
        d->route = hub->route | (uint32_t)port << (4 * hub->level);
        if (speed < SPEED_HIGH) {
            int here = hub->speed == SPEED_HIGH;
            d->translator_slot = here ? hub->slot : hub->translator_slot;
            d->translator_port = here ? port : hub->translator_port;
        }
    }

    const char *problem = "does not accept an address";
    int code = xhci_add_device(d);
    if (code == CODE_SUCCESS) {
        thread_sleep_ms(10);
        // Les 8 premiers octets donnent la taille des paquets de commande, que
        // seuls les périphériques à 12 Mbit/s peuvent choisir
        problem = "does not describe itself";
        int ok = get_descriptor(d, DESC_DEVICE, 0, 0, 8) == 8;
        if (ok && speed == SPEED_FULL && d->data[7] > 8)
            ok = xhci_set_packet_size(d, d->data[7]) == CODE_SUCCESS;
        if (ok && get_descriptor(d, DESC_DEVICE, 0, 0, 18) == 18)
            problem = 0;
        code = d->transfer_code;
    }
    if (problem) {
        remove_device(d);
        return add_failed(place, problem, code);
    }
    place->device = d;
    place->problem = 0;
    d->class = d->data[4];
    d->vendor = (uint16_t)(d->data[8] | d->data[9] << 8);
    d->product = (uint16_t)(d->data[10] | d->data[11] << 8);
    int configurations = d->data[17];
    read_name(d, d->data[15]);

    // Une configuration est une façon de se servir du périphérique. Presque tous
    // n'en ont qu'une. Les adaptateurs réseau en ont souvent plusieurs : la première
    // demande un pilote écrit pour leur puce, une autre suit une norme que
    // usb_network.c connaît. On les lit toutes, et on garde celle qu'il préfère.
    int chosen = 0, best = 0, loaded = 0, length = -1;
    for (int n = 0; n < configurations && n < MAX_CONFIGURATIONS; n++) {
        length = read_configuration(d, n);
        loaded = n;
        if (length < 0)
            break;
        int rank = usb_network_rank(d->data, length);
        if (rank > best) {
            best = rank;
            chosen = n;
        }
    }
    if (loaded != chosen || length < 0)
        length = read_configuration(d, chosen);
    if (length < 0)
        return device_problem(d, "does not describe its configuration", d->transfer_code);
    int number = d->data[5];
    // Une carte réseau a deux interfaces, voir usb_network.c
    int interface = usb_network_match(d, d->data, length) ? 0 : choose_interface(d, d->data, length);
    if (interface < 0)
        return 1;
    if (usb_request(d, 0x00, SET_CONFIGURATION, (uint16_t)number, 0, 0) < 0)
        return device_problem(d, "refuses its configuration", d->transfer_code);
    if (d->kind == USB_KEYBOARD)
        start_keyboard(d, interface);
    else if (d->kind == USB_NETWORK)
        start_network(d);
    else if (d->kind == USB_STORAGE)
        start_storage(d, interface);
    else if (d->level < MAX_LEVEL)
        start_hub(d);
    else
        device_problem(d, "too many hubs in a row", 0);
    return 1;
}

// Regarde un port qui a changé, et agit en conséquence
static void check_port(struct xhci *c, struct usb_device *hub, int port)
{
    struct usb_port *place = port_of(c, hub, port);
    place->changed = 0;
    int replugged = port_take_change(c, hub, port);
    int connected = port_connected(c, hub, port);

    if (place->device && (!connected || replugged || !port_enabled(c, hub, port))) {
        remove_device(place->device);
        place->device = 0;
        replugged = 1;
    }
    if (!connected) {
        place->problem = 0;
        return;
    }
    // Déjà reconnu, ou déjà essayé en vain
    if (place->device || (place->problem && !replugged))
        return;

    // Le contact tremble un peu au branchement : attendre qu'il soit stable
    thread_sleep_ms(100);
    for (int attempt = 0; attempt < 3 && !place->device; attempt++) {
        if (c->problem || !port_connected(c, hub, port))
            return;
        if (attempt)
            thread_sleep_ms((uint32_t)attempt * 200);
        add_device(c, hub, port);
    }
}

// Regarde tous les ports signalés sous ce hub (0 : ceux du contrôleur), et fait
// repartir les canaux en erreur. Renvoie 1 s'il y avait du travail.
static int check_tree(struct xhci *c, struct usb_device *hub)
{
    int count = hub ? hub->port_count : c->port_count, worked = 0;
    for (int p = 1; p <= count; p++) {
        struct usb_port *place = port_of(c, hub, p);
        if (place->changed) {
            check_port(c, hub, p);
            worked = 1;
        }
        struct usb_device *d = place->device;
        if (!d)
            continue;
        if (d->channel_broken) {
            // Souvent, c'est qu'on vient de le débrancher : le port le dira
            d->channel_broken = 0;
            if (d->kind == USB_NETWORK)
                usb_network_restart(d);
            else if (++d->channel_errors > 5 || !xhci_restart_channel(d))
                device_problem(d, "its channel stopped working", d->transfer_code);
            worked = 1;
        }
        if (d->kind == USB_KEYBOARD)
            usb_keyboard_repeat(&d->keyboard);
        worked |= check_tree(c, d);
    }
    return worked;
}

static int count_keyboards(const struct usb_port *ports, int count)
{
    int n = 0;
    for (int p = 1; p <= count; p++) {
        const struct usb_device *d = ports[p].device;
        if (d)
            n += (d->kind == USB_KEYBOARD && !d->problem) + count_keyboards(d->ports, d->port_count);
    }
    return n;
}

// ── Le thread d'un contrôleur ──
void usb_run(struct xhci *c, void (*function)(void *), void *argument)
{
    if (c->owner == thread_current()) {
        function(argument);
        return;
    }
    struct usb_work w = { .function = function, .argument = argument };
    uint64_t flags = spin_lock(&c->lock);
    struct usb_work **p = &c->works;
    while (*p)
        p = &(*p)->next;
    *p = &w;
    c->signal = 1;
    wake_one(&c->waiting);
    while (!w.done)
        wait_on(&w.waiting, &c->lock);
    spin_unlock(&c->lock, flags);
}

// Exécute le premier travail demandé. Renvoie 0 s'il n'y en a pas.
static int run_work(struct xhci *c)
{
    uint64_t flags = spin_lock(&c->lock);
    struct usb_work *w = c->works;
    if (w)
        c->works = w->next;
    spin_unlock(&c->lock, flags);
    if (!w)
        return 0;
    w->function(w->argument);
    flags = spin_lock(&c->lock);
    w->done = 1;                        // dès le verrou rendu, w n'existe plus
    wake_one(&w->waiting);
    spin_unlock(&c->lock, flags);
    return 1;
}

static void serve(void *argument)
{
    int n = (int)(uint64_t)argument;
    struct xhci *c = controllers[n];
    c->owner = thread_current();
    for (;;) {
        mutex_lock(&locks[n]);
        // En panne, il faut encore répondre aux demandes : elles échoueront
        while (run_work(c) | (!c->problem && check_tree(c, 0)))
            ;
        mutex_unlock(&locks[n]);
        // Sans clavier, l'interruption suffit. Avec un clavier, il faut aussi
        // revenir souvent : une touche est peut-être à répéter.
        xhci_wait(c, count_keyboards(c->ports, c->port_count) ? 10 : 500);
    }
}

// ── L'affichage ──
static const char *kind(const struct usb_device *d)
{
    return d->kind == USB_KEYBOARD ? "keyboard" : d->class == CLASS_HUB ? "hub"
         : d->kind == USB_NETWORK ? usb_network_name(d)
         : d->storage ? usb_storage_name(d->storage)
         : d->class == CLASS_STORAGE ? "storage" : "not used";
}

static void print_ports(const struct usb_port *ports, int count, int indent)
{
    static const char *speeds[] = { "?", "12 Mbit/s", "1.5 Mbit/s", "480 Mbit/s" };
    for (int p = 1; p <= count; p++) {
        const struct usb_device *d = ports[p].device;
        if (!d && !ports[p].problem)
            continue;
        for (int i = 0; i < indent; i++)
            kprintf(" ");
        kprintf("port %d: ", p);
        if (!d) {
            kprintf("NOT RECOGNIZED, %s (code %d)\n", ports[p].problem, ports[p].code);
            continue;
        }
        kprintf("%s %04x:%04x, %s, %s", d->name[0] ? d->name : "device", d->vendor,
                d->product, d->speed < SPEED_SUPER ? speeds[d->speed] : "USB 3", kind(d));
        if (d->problem)
            kprintf(", PROBLEM: %s (code %d)", d->problem, d->problem_code);
        kprintf("\n");
        print_ports(d->ports, d->port_count, indent + 2);
    }
}

static void print_controller(const struct xhci *c)
{
    kprintf("  controller %04x:%04x at %02x:%02x.%d: ", c->pci.vendor, c->pci.device,
            c->pci.bus, c->pci.slot, c->pci.function);
    if (c->version)
        kprintf("xHCI %x.%02x, %d ports, ", c->version >> 8, c->version & 0xFF, c->port_count);
    if (c->problem)
        kprintf("NOT WORKING, %s (0x%x)\n", c->problem, c->problem_value);
    else
        kprintf("%s\n", c->interrupts_seen ? "interrupt received"
                                           : "no interrupt yet, checked 100 times per second");
    if (c->ports)
        print_ports(c->ports, c->port_count, 4);
}

void usb_print(void)
{
    for (int i = 0; i < controller_count; i++) {
        mutex_lock(&locks[i]);
        print_controller(controllers[i]);
        mutex_unlock(&locks[i]);
    }
    if (old_controllers)
        kprintf("  %d older controllers (USB 1 or 2), not supported\n", old_controllers);
    if (!controller_count)
        kprintf("  no xHCI controller found\n");
}

// Une ligne par périphérique : « 1-2.3 8087:0036 e0 12M - nom », ou « 1-5 problem ... ».
// `place` est l'endroit où est cette liste de ports : « 1- » ou « 1-2. »
static int describe_ports(char *text, int size, const char *place, const struct usb_port *ports,
                          int count)
{
    static const char *speeds[] = { "?", "12M", "1.5M", "480M", "5G+" };
    int n = 0;
    for (int p = 1; p <= count && n < size - 1; p++) {
        const struct usb_device *d = ports[p].device;
        char inside[32];
        if (!d) {
            if (ports[p].problem)
                n += format_text(text + n, size - n, "%s%d problem %s\n", place, p,
                                 ports[p].problem);
            continue;
        }
        const char *use = d->problem ? "failed" : d->kind == USB_OTHER ? "-" : kind(d);
        n += format_text(text + n, size - n, "%s%d %04x:%04x %02x %s %s %s\n", place, p,
                         d->vendor, d->product, d->class,
                         speeds[d->speed < SPEED_SUPER ? d->speed : SPEED_SUPER], use, d->name);
        format_text(inside, sizeof(inside), "%s%d.", place, p);
        if (n < size - 1)
            n += describe_ports(text + n, size - n, inside, d->ports, d->port_count);
    }
    return n;
}

int usb_describe(char *text, int size)
{
    int n = 0;
    text[0] = 0;
    for (int i = 0; i < controller_count && n < size - 1; i++) {
        char place[8];
        format_text(place, sizeof(place), "%d-", i + 1);
        mutex_lock(&locks[i]);
        if (controllers[i]->ports)
            n += describe_ports(text + n, size - n, place, controllers[i]->ports,
                                controllers[i]->port_count);
        mutex_unlock(&locks[i]);
    }
    return n;
}

int usb_keyboard_count(void)
{
    int n = 0;
    for (int i = 0; i < controller_count; i++) {
        mutex_lock(&locks[i]);
        if (!controllers[i]->problem)
            n += count_keyboards(controllers[i]->ports, controllers[i]->port_count);
        mutex_unlock(&locks[i]);
    }
    return n;
}

// ── Le démarrage ──
static void on_interrupt(struct interrupt_frame *f)
{
    xhci_interrupt(controllers[f->vector - VECTOR_USB]);
}

static void found(const struct pci_device *d)
{
    if (d->class >> 8 != CLASS_USB)
        return;
    int interface = d->class & 0xFF;
    if (interface < INTERFACE_XHCI)
        old_controllers++;
    if (interface != INTERFACE_XHCI || controller_count == MAX_CONTROLLERS)
        return;
    struct xhci *c = kmalloc(sizeof(*c));
    if (!c)
        return;
    memset(c, 0, sizeof(*c));
    c->pci = *d;
    controllers[controller_count++] = c;
}

// Après la mise en marche, les périphériques apparaissent peu à peu. On attend
// que plus rien ne bouge depuis 300 ms, pendant 1,5 s au plus.
static void wait_for_ports(struct xhci *c)
{
    int before = 0;
    for (int ms = 0, quiet = 0; ms < 1500 && quiet < 300; ms += 50, quiet += 50) {
        xhci_wait(c, 0);
        thread_sleep_ms(50);
        int now = 0;
        for (int p = 1; p <= c->port_count; p++)
            now += xhci_port_connected(c, p) != 0;
        if (now != before)
            quiet = 0;
        before = now;
    }
}

int usb_init(void)
{
    int working = 0, units = iommu_turn_off();
    if (units)
        kprintf("  memory protection left on by the firmware: turned off (%d units)\n", units);
    pci_scan(found);
    for (int i = 0; i < controller_count; i++) {
        struct xhci *c = controllers[i];
        c->owner = thread_current();    // nous, jusqu'à la création de son thread
        if (!xhci_start(c, VECTOR_USB + i, on_interrupt))
            continue;
        wait_for_ports(c);
        for (int p = 1; p <= c->port_count; p++)
            check_port(c, 0, p);
        xhci_wait(c, 0);
        if (c->problem)
            continue;
        working++;
        thread_create("usb", serve, (void *)(uint64_t)i);
    }
    usb_print();
    return working;
}
