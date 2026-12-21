// kernel/drivers/usb/xhci.c : le contrôleur USB 3 (eXtensible Host Controller)
//
// Le noyau et le contrôleur se parlent surtout par la mémoire, avec des
// « anneaux » : des tableaux de petites fiches de 16 octets, les TRB.
//   anneau de commandes    noyau -> contrôleur   « ajoute un périphérique »...
//   anneaux de transfert   noyau -> contrôleur   « lis 18 octets ici »...
//   anneau d'événements    contrôleur -> noyau   « c'est fait », « ça a bougé »
//
// Chaque fiche a un bit « cycle » qui change de valeur à chaque tour : il dit
// si elle est nouvelle ou si elle date du tour d'avant. Après avoir écrit une
// fiche, on « sonne » (doorbell) pour que le contrôleur aille la lire.
//
// Le contrôleur donne à chaque périphérique un numéro, le « slot », et lit sa
// description dans des « contextes » : un pour le périphérique, puis un par
// canal (endpoint).
#include "drivers/usb/xhci.h"
#include "arch/x86_64/cpu.h"
#include "drivers/clock.h"
#include "lib/memory.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

struct trb {
    uint64_t data;
    uint32_t status, control;
};
_Static_assert(sizeof(struct trb) == 16, "trb: wrong size");

#define RING_SIZE       256             // une page
#define REGISTERS_SIZE  0x10000

// ── Registres ──
// Capacités
#define CAP_LENGTH      0x00            // et version
#define CAP_PARAMS1     0x04
#define CAP_PARAMS2     0x08
#define CAP_PARAMS3     0x10
#define CAP_DOORBELLS   0x14
#define CAP_RUNTIME     0x18
#define PARAMS3_64BIT   (1u << 0)
#define PARAMS3_BIG_CONTEXTS (1u << 2)
#define PARAMS3_PORT_POWER (1u << 3)

// Fonctionnement
#define OP_COMMAND      0x00
#define OP_STATUS       0x04
#define OP_PAGE_SIZE    0x08
#define OP_RING         0x18
#define OP_CONTEXTS     0x30
#define OP_CONFIG       0x38
#define OP_PORTS        0x400
#define COMMAND_RUN     (1u << 0)
#define COMMAND_RESET   (1u << 1)
#define COMMAND_INTERRUPTS (1u << 2)
#define STATUS_HALTED   (1u << 0)
#define STATUS_ERROR    (1u << 2 | 1u << 12)
#define STATUS_EVENT    (1u << 3)
#define STATUS_NOT_READY (1u << 11)

// Interruptions et événements
#define RT_MANAGEMENT   0x20
#define RT_MODERATION   0x24
#define RT_TABLE_SIZE   0x28
#define RT_TABLE        0x30
#define RT_DEQUEUE      0x38
#define MODERATION      160             // 40 µs au moins entre deux interruptions
#define EVENT_BUSY      (1u << 3)

// Un port
#define PORT_CONNECTED  (1u << 0)
#define PORT_ENABLED    (1u << 1)
#define PORT_RESET      (1u << 4)
#define PORT_POWER      (1u << 9)
#define PORT_CONNECT_CHANGE (1u << 17)
#define PORT_ENABLE_CHANGE (1u << 18)
#define PORT_CHANGES    (0x7Fu << 17)
#define PORT_WARM_RESET (1u << 31)      // USB 3
// Écrire 1 dans certains bits d'un port les efface ou le coupe : on ne recopie
// que ceux-ci, et on ajoute ce qu'on veut changer
#define PORT_KEEP       (PORT_POWER | 3u << 14 | 7u << 25)

// ── Les fiches ──
#define CYCLE           (1u << 0)
#define TOGGLE_CYCLE    (1u << 1)       // fin de l'anneau : le cycle change
#define ON_SHORT        (1u << 2)       // prévenir s'il manque des octets
#define ON_COMPLETION   (1u << 5)       // prévenir quand c'est fait
#define IMMEDIATE       (1u << 6)       // les données sont dans la fiche
#define DIRECTION_IN    (1u << 16)
#define TYPE(n)         ((uint32_t)(n) << 10)
#define GET_TYPE(v)     ((v) >> 10 & 63)
enum {
    TRB_NORMAL = 1, TRB_SETUP = 2, TRB_DATA = 3, TRB_STATUS = 4, TRB_LINK = 6,
    TRB_ENABLE_SLOT = 9, TRB_DISABLE_SLOT = 10, TRB_ADDRESS_DEVICE = 11,
    TRB_CONFIGURE = 12, TRB_EVALUATE = 13, TRB_RESET_ENDPOINT = 14,
    TRB_STOP_ENDPOINT = 15, TRB_SET_DEQUEUE = 16,
    EVENT_TRANSFER = 32, EVENT_COMMAND = 33, EVENT_PORT = 34,
};

// Les types de canaux, dans leur contexte
#define ENDPOINT_CONTROL 4
#define ENDPOINT_IN 4                   // à ajouter au type, 2 ou 3, pour l'arrivée

#define CONTROL_CHANNEL 1               // numéro du canal de commande

static uint32_t read32(volatile uint8_t *base, uint32_t at)
{
    return *(volatile uint32_t *)(base + at);
}

static void write32(volatile uint8_t *base, uint32_t at, uint32_t v)
{
    // Le compilateur doit avoir fini d'écrire en mémoire ce que le contrôleur
    // va y lire
    __asm__ volatile ("" : : : "memory");
    *(volatile uint32_t *)(base + at) = v;
}

static void write64(volatile uint8_t *base, uint32_t at, uint64_t v)
{
    write32(base, at, (uint32_t)v);
    write32(base, at + 4, (uint32_t)(v >> 32));
}

static void ring_doorbell(struct xhci *c, int slot, int channel)
{
    write32((volatile uint8_t *)c->doorbells, (uint32_t)slot * 4, (uint32_t)channel);
}

// Une page à zéro, que le contrôleur lira ou écrira
static uint64_t new_page(void)
{
    uint64_t p = pmm_alloc(1);
    if (p)
        memset(phys_to_virt(p), 0, PAGE_SIZE);
    return p;
}

static void free_page(const void *address)
{
    if (address)
        pmm_free(virt_to_phys(address), 1);
}

static int channel_number(const struct usb_channel *h)
{
    return h->endpoint * 2 + h->in;
}

static uint64_t deadline(uint32_t ms)
{
    return timer_ticks() + ((uint64_t)ms * TIMER_HZ + 999) / 1000 + 1;
}

// ── Les anneaux ──
static int ring_init(struct ring *r)
{
    uint64_t page = new_page();
    if (!page)
        return 0;
    r->entries = phys_to_virt(page);
    r->next = 0;
    r->cycle = CYCLE;
    r->entries[RING_SIZE - 1].data = page;      // la dernière renvoie au début
    return 1;
}

static uint64_t ring_position(const struct ring *r)
{
    return virt_to_phys((const void *)&r->entries[r->next]);
}

// Ajoute une fiche et renvoie son adresse physique. Le bit cycle est écrit en
// dernier : c'est lui qui la rend valable.
static uint64_t ring_add(struct ring *r, uint64_t data, uint32_t status, uint32_t control)
{
    uint64_t address = ring_position(r);
    volatile struct trb *t = &r->entries[r->next];
    t->data = data;
    t->status = status;
    __atomic_store_n(&t->control, control | r->cycle, __ATOMIC_RELEASE);
    if (++r->next == RING_SIZE - 1) {
        __atomic_store_n(&r->entries[r->next].control,
                         TYPE(TRB_LINK) | TOGGLE_CYCLE | r->cycle, __ATOMIC_RELEASE);
        r->next = 0;
        r->cycle ^= CYCLE;
    }
    return address;
}

// ── Les événements ──
static void on_transfer(struct xhci *c, uint64_t trb, uint32_t status, uint32_t control)
{
    struct usb_device *d = c->devices[control >> 24];
    int channel = control >> 16 & 31, code = status >> 24;
    uint32_t missing = status & 0xFFFFFF;
    if (!d)
        return;
    if (channel == CONTROL_CHANNEL) {
        // Trop court : la fiche finale suivra, avec le vrai résultat
        if (code == CODE_SHORT_PACKET && trb != d->status_trb)
            d->missing = missing;
        else if (code != CODE_SUCCESS || trb == d->status_trb)
            d->transfer_code = code;
        return;
    }
    struct usb_channel *h = d->channels;
    while (h < d->channels + d->channel_count && channel_number(h) != channel)
        h++;
    if (h == d->channels + d->channel_count)
        return;
    if (h->type == CHANNEL_BULK && h->listening) {
        if (trb != h->trb)
            return;
        h->listening = 0;
        int ok = code == CODE_SUCCESS || code == CODE_SHORT_PACKET;
        if (!ok)
            d->channel_broken = 1;
        usb_network_receive(d, ok ? (int)(h->trb_length - missing) : -1);
    } else if (h->type == CHANNEL_BULK) {
        if (trb == h->trb) {
            h->missing = missing;
            h->code = code;
        }
    } else if (code == CODE_SUCCESS || code == CODE_SHORT_PACKET) {
        d->channel_errors = 0;
        usb_receive(d, h->packet_size - (int)missing);
        xhci_listen(d);
    } else
        d->channel_broken = 1;
}

static void process_events(struct xhci *c)
{
    for (;;) {
        volatile struct trb *t = &c->events[c->event_next];
        uint32_t control = __atomic_load_n(&t->control, __ATOMIC_ACQUIRE);
        if ((control & CYCLE) != c->event_cycle)
            break;
        uint64_t data = t->data;
        uint32_t status = t->status;
        if (++c->event_next == RING_SIZE) {
            c->event_next = 0;
            c->event_cycle ^= CYCLE;
        }
        switch (GET_TYPE(control)) {
        case EVENT_TRANSFER:
            on_transfer(c, data, status, control);
            break;
        case EVENT_COMMAND:
            if (data == c->command_trb) {
                c->command_slot = control >> 24;
                c->command_code = status >> 24;
            }
            break;
        case EVENT_PORT: {
            int port = data >> 24 & 0xFF;
            if (port >= 1 && port <= c->port_count)
                c->ports[port].changed = 1;
            break;
        }
        }
    }
    // Dire jusqu'où on a lu, ce qui autorise aussi la prochaine interruption
    write64(c->runtime, RT_DEQUEUE,
            virt_to_phys((const void *)&c->events[c->event_next]) | EVENT_BUSY);
}

void xhci_interrupt(struct xhci *c)
{
    write32(c->operational, OP_STATUS, STATUS_EVENT);
    write32(c->runtime, RT_MANAGEMENT, 3);      // acquittée, et toujours permise
    uint64_t flags = spin_lock(&c->lock);
    c->signal = 1;
    c->interrupts_seen = 1;
    wake_one(&c->waiting);
    spin_unlock(&c->lock, flags);
}

void xhci_wait(struct xhci *c, uint32_t ms)
{
    uint64_t flags = spin_lock(&c->lock);
    if (!c->signal) {
        // Sans interruption, il faut aller voir soi-même, souvent
        if (!c->interrupts_seen && ms > 8)
            ms = 8;
        wait_on_ms(&c->waiting, &c->lock, ms);
    }
    c->signal = 0;
    spin_unlock(&c->lock, flags);
    process_events(c);
}

// Attend que *code soit rempli par un événement
static int wait_code(struct xhci *c, const int *code, uint32_t ms)
{
    uint64_t end = deadline(ms);
    process_events(c);
    while (!*code && timer_ticks() < end)
        xhci_wait(c, 50);
    return *code;
}

// ── Les commandes ──
static int command(struct xhci *c, uint64_t data, uint32_t control)
{
    if (c->problem)                     // déjà en panne : ne plus attendre
        return CODE_TIMEOUT;
    c->command_code = 0;
    c->command_trb = ring_add(&c->commands, data, 0, control);
    ring_doorbell(c, 0, 0);
    if (!wait_code(c, &c->command_code, 5000)) {
        c->problem = "does not answer commands";
        c->problem_value = read32(c->operational, OP_STATUS);
    }
    return c->command_code;
}

static int device_command(struct usb_device *d, int type, uint64_t data, int channel)
{
    return command(d->controller, data,
                   TYPE(type) | (uint32_t)d->slot << 24 | (uint32_t)channel << 16);
}

// ── Les contextes ──
// La description qu'on donne au contrôleur commence par un contexte de plus,
// qui dit lesquels des suivants il doit lire
static volatile uint32_t *input_context(struct usb_device *d, int n)
{
    return phys_to_virt(d->input + (uint64_t)((n + 1) * d->controller->context_size));
}

static void select_contexts(struct usb_device *d, uint32_t which)
{
    volatile uint32_t *control = phys_to_virt(d->input);
    control[0] = 0;
    control[1] = which;
}

static void describe_channel(volatile uint32_t *context, int type, int packet_size,
                             int burst, int interval, const struct ring *r)
{
    // Ce qu'un canal à intervalles réguliers peut prendre à chaque fois
    uint32_t bytes = type == ENDPOINT_IN + CHANNEL_INTERRUPT
                   ? (uint32_t)(packet_size * (burst + 1)) : 0;
    context[0] = (uint32_t)interval << 16;
    context[1] = 3u << 1 | (uint32_t)type << 3 | (uint32_t)burst << 8     // 3 essais
               | (uint32_t)packet_size << 16;
    uint64_t start = ring_position(r) | r->cycle;
    context[2] = (uint32_t)start;
    context[3] = (uint32_t)(start >> 32);
    context[4] = type == ENDPOINT_CONTROL ? 8 : bytes << 16 | (uint32_t)packet_size;
}

int xhci_add_device(struct usb_device *d)
{
    struct xhci *c = d->controller;
    static const int packet_sizes[] = { 0, 8, 8, 64 };
    int packet_size = d->speed < SPEED_SUPER ? packet_sizes[d->speed] : 512;

    uint64_t data = new_page();
    if (data) {
        d->data = phys_to_virt(data);
        d->channel_data = d->data + USB_DATA_SIZE;
    }
    d->input = new_page();
    d->output = new_page();
    if (!data || !d->input || !d->output || !ring_init(&d->control_ring))
        return CODE_TIMEOUT;

    int code = command(c, 0, TYPE(TRB_ENABLE_SLOT)
                             | (uint32_t)c->port_slot_type[d->root_port] << 16);
    if (code != CODE_SUCCESS)
        return code;
    d->slot = c->command_slot;
    c->devices[d->slot] = d;
    c->contexts[d->slot] = d->output;

    select_contexts(d, 3);              // le périphérique et son canal de commande
    volatile uint32_t *context = input_context(d, 0);
    context[0] = d->route | (uint32_t)d->speed << 20 | 1u << 27;
    context[1] = (uint32_t)d->root_port << 16;
    context[2] = (uint32_t)d->translator_slot | (uint32_t)d->translator_port << 8;
    describe_channel(input_context(d, 1), ENDPOINT_CONTROL, packet_size, 0, 0,
                     &d->control_ring);
    return device_command(d, TRB_ADDRESS_DEVICE, d->input, 0);
}

void xhci_forget_device(struct usb_device *d)
{
    struct xhci *c = d->controller;
    if (d->slot) {
        // Sans réponse, le contrôleur se sert peut-être encore de cette
        // mémoire : mieux vaut la perdre que la donner à quelqu'un d'autre
        int code = device_command(d, TRB_DISABLE_SLOT, 0, 0);
        c->devices[d->slot] = 0;
        if (code == CODE_TIMEOUT)
            return;
        c->contexts[d->slot] = 0;
    }
    free_page(d->data);
    if (d->input)
        pmm_free(d->input, 1);
    if (d->output)
        pmm_free(d->output, 1);
    free_page((const void *)d->control_ring.entries);
    for (int i = 0; i < d->channel_count; i++)
        free_page((const void *)d->channels[i].ring.entries);
}

int xhci_set_packet_size(struct usb_device *d, int size)
{
    select_contexts(d, 1u << CONTROL_CHANNEL);
    volatile uint32_t *context = input_context(d, 1);
    context[1] = (context[1] & 0xFFFF) | (uint32_t)size << 16;
    return device_command(d, TRB_EVALUATE, d->input, 0);
}

int xhci_configure(struct usb_device *d)
{
    volatile uint32_t *in = input_context(d, 0), *out = phys_to_virt(d->output);
    uint32_t which = 1;
    int highest = 0;
    for (int i = 0; i < d->channel_count; i++) {
        struct usb_channel *h = &d->channels[i];
        int n = channel_number(h);
        if (!ring_init(&h->ring))
            return CODE_TIMEOUT;
        describe_channel(input_context(d, n), h->type + (h->in ? ENDPOINT_IN : 0),
                         h->packet_size, h->burst, h->interval, &h->ring);
        which |= 1u << n;
        if (n > highest)
            highest = n;
    }
    select_contexts(d, which);
    for (int i = 0; i < 3; i++)
        in[i] = out[i];
    in[0] = (in[0] & ~(31u << 27)) | (uint32_t)highest << 27;
    if (d->port_count) {                // un hub
        in[0] |= 1u << 26;
        in[1] = (in[1] & 0x00FFFFFF) | (uint32_t)d->port_count << 24;
        if (d->speed == SPEED_HIGH)
            in[2] |= (uint32_t)d->think_time << 16;
    }
    return device_command(d, TRB_CONFIGURE, d->input, 0);
}

// ── Les transferts ──

// Après une erreur, le contrôleur n'avance plus sur ce canal. On le débloque, et
// on le fait repartir de la prochaine fiche libre.
static int recover(struct usb_device *d, int channel, struct ring *r, int timeout)
{
    device_command(d, timeout ? TRB_STOP_ENDPOINT : TRB_RESET_ENDPOINT, 0, channel);
    return device_command(d, TRB_SET_DEQUEUE, ring_position(r) | r->cycle, channel);
}

int usb_request(struct usb_device *d, uint8_t type, uint8_t request,
                uint16_t value, uint16_t index, uint16_t length)
{
    struct xhci *c = d->controller;
    struct ring *r = &d->control_ring;
    int in = type & 0x80;
    d->transfer_code = 0;
    d->missing = 0;
    if (c->problem)
        return -1;

    // Trois étapes : la demande, les données s'il y en a, puis l'accusé de
    // réception, dans l'autre sens
    ring_add(r, type | (uint64_t)request << 8 | (uint64_t)value << 16
                | (uint64_t)index << 32 | (uint64_t)length << 48,
             8, TYPE(TRB_SETUP) | IMMEDIATE | (!length ? 0 : in ? 3u << 16 : 2u << 16));
    if (length)
        ring_add(r, virt_to_phys(d->data), length,
                 TYPE(TRB_DATA) | ON_SHORT | (in ? DIRECTION_IN : 0));
    // Son adresse doit être connue avant que la réponse arrive
    d->status_trb = ring_position(r);
    ring_add(r, 0, 0, TYPE(TRB_STATUS) | ON_COMPLETION | (length && in ? 0 : DIRECTION_IN));
    ring_doorbell(c, d->slot, CONTROL_CHANNEL);

    int code = wait_code(c, &d->transfer_code, 1000);
    if (code == CODE_SUCCESS)
        return length - (int)d->missing;
    recover(d, CONTROL_CHANNEL, r, code == CODE_TIMEOUT);
    d->transfer_code = code;            // recover a pu recevoir un autre événement
    return -1;
}

void xhci_listen(struct usb_device *d)
{
    struct usb_channel *h = &d->channels[0];
    ring_add(&h->ring, virt_to_phys(d->channel_data), (uint32_t)h->packet_size,
             TYPE(TRB_NORMAL) | ON_SHORT | ON_COMPLETION);
    ring_doorbell(d->controller, d->slot, channel_number(h));
}

void xhci_listen_bulk(struct usb_device *d, int channel, uint64_t address, uint32_t length)
{
    struct usb_channel *h = &d->channels[channel];
    if (d->controller->problem)
        return;
    h->listening = 1;
    h->trb_length = length;
    h->trb = ring_position(&h->ring);
    ring_add(&h->ring, address, length, TYPE(TRB_NORMAL) | ON_SHORT | ON_COMPLETION);
    ring_doorbell(d->controller, d->slot, channel_number(h));
}

int usb_clear_halt(struct usb_device *d, int channel)
{
    struct usb_channel *h = &d->channels[channel];
    recover(d, channel_number(h), &h->ring, 0);
    // Le périphérique doit lui aussi repartir de zéro : CLEAR_FEATURE(HALT)
    return usb_request(d, 0x02, 1, 0, (uint16_t)(h->endpoint | (h->in ? 0x80 : 0)), 0) >= 0;
}

int xhci_restart_channel(struct usb_device *d)
{
    if (!usb_clear_halt(d, 0))
        return 0;
    xhci_listen(d);
    return 1;
}

int usb_bulk(struct usb_device *d, int channel, uint64_t address, uint32_t length)
{
    struct xhci *c = d->controller;
    struct usb_channel *h = &d->channels[channel];
    d->transfer_code = 0;
    if (c->problem)
        return -1;
    h->code = 0;
    h->trb = ring_position(&h->ring);
    ring_add(&h->ring, address, length, TYPE(TRB_NORMAL) | ON_SHORT | ON_COMPLETION);
    ring_doorbell(c, d->slot, channel_number(h));
    int code = wait_code(c, &h->code, 5000);
    d->transfer_code = code;
    if (code == CODE_SUCCESS || code == CODE_SHORT_PACKET)
        return (int)(length - h->missing);
    if (code != CODE_STALL)             // sinon, à l'appelant de débloquer
        recover(d, channel_number(h), &h->ring, code == CODE_TIMEOUT);
    d->transfer_code = code;
    return -1;
}

// ── Les ports ──
static uint32_t port_read(struct xhci *c, int port)
{
    return read32(c->operational, OP_PORTS + 16 * (uint32_t)(port - 1));
}

static void port_write(struct xhci *c, int port, uint32_t bits)
{
    uint32_t keep = port_read(c, port) & PORT_KEEP;
    write32(c->operational, OP_PORTS + 16 * (uint32_t)(port - 1), keep | bits);
}

int xhci_port_connected(struct xhci *c, int port)
{
    return port_read(c, port) & PORT_CONNECTED;
}

int xhci_port_enabled(struct xhci *c, int port)
{
    return (port_read(c, port) & PORT_ENABLED) != 0;
}

int xhci_port_take_change(struct xhci *c, int port)
{
    uint32_t changes = port_read(c, port) & PORT_CHANGES;
    if (changes)
        port_write(c, port, changes);           // écrire 1 les efface
    return (changes & PORT_CONNECT_CHANGE) != 0;
}

int xhci_port_reset(struct xhci *c, int port)
{
    // Un port USB 3 s'active tout seul. S'il n'y arrive pas, il faut insister.
    int usb3 = c->port_version[port] == 3;
    if (!usb3 || !xhci_port_enabled(c, port)) {
        port_write(c, port, usb3 ? PORT_WARM_RESET : PORT_RESET);
        for (int ms = 0; ms < 500; ms += 10) {
            thread_sleep_ms(10);
            uint32_t v = port_read(c, port);
            if (!(v & PORT_RESET) && v & PORT_ENABLED)
                break;
        }
        thread_sleep_ms(10);                    // le laisser reprendre ses esprits
    }
    uint32_t v = port_read(c, port);
    port_write(c, port, v & PORT_CHANGES);
    return v & PORT_ENABLED ? (int)(v >> 10 & 15) : 0;
}

// ── Le démarrage ──
static int failed(struct xhci *c, const char *problem, uint32_t value)
{
    c->problem = problem;
    c->problem_value = value;
    return 0;
}

// Attend que ces bits prennent cette valeur
static int wait_bits(volatile uint8_t *base, uint32_t at, uint32_t bits, uint32_t wanted, int ms)
{
    for (; ms > 0; ms -= 5) {
        uint32_t v = read32(base, at);
        if (v != 0xFFFFFFFF && (v & bits) == wanted)
            return 1;
        thread_sleep_ms(5);
    }
    return 0;
}

// Les capacités étendues forment une liste. Deux nous intéressent : la prise en
// main par le firmware, et le rôle de chaque port.
static void read_extended_capabilities(struct xhci *c)
{
    uint32_t at = (read32(c->capabilities, CAP_PARAMS3) >> 16) * 4;
    for (int i = 0; at && at + 16 <= REGISTERS_SIZE && i < 64; i++) {
        uint32_t v = read32(c->capabilities, at);
        if ((v & 0xFF) == 1) {
            // Le firmware se sert de l'USB tant qu'on ne le lui prend pas, pour
            // son menu ou pour imiter un clavier PS/2. Bit 24 : à nous ;
            // bit 16 : encore à lui. On coupe ensuite ses interruptions (SMI).
            write32(c->capabilities, at, v | 1u << 24);
            wait_bits(c->capabilities, at, 1u << 16, 0, 1000);
            write32(c->capabilities, at, (read32(c->capabilities, at) & ~(1u << 16)) | 1u << 24);
            uint32_t smi = read32(c->capabilities, at + 4);
            write32(c->capabilities, at + 4, (smi & 0x000E1FEE) | 7u << 29);
        } else if ((v & 0xFF) == 2) {
            uint32_t range = read32(c->capabilities, at + 8);
            int first = range & 0xFF, count = range >> 8 & 0xFF;
            for (int p = first; p && p < first + count && p <= c->port_count; p++) {
                c->port_version[p] = (uint8_t)(v >> 24);
                c->port_slot_type[p] = read32(c->capabilities, at + 12) & 31;
            }
        }
        uint32_t next = v >> 8 & 0xFF;
        at = next ? at + next * 4 : 0;
    }
}

// Le contrôleur demande parfois de la mémoire pour son propre usage
static int give_scratch_memory(struct xhci *c)
{
    uint32_t params = read32(c->capabilities, CAP_PARAMS2);
    uint32_t count = (params >> 21 & 31) << 5 | params >> 27;
    if (!count)
        return 1;
    uint64_t list = pmm_alloc(2);       // au plus 1023 adresses
    if (!list)
        return 0;
    uint64_t *addresses = phys_to_virt(list);
    memset(addresses, 0, 2 * PAGE_SIZE);
    for (uint32_t i = 0; i < count; i++)
        if (!(addresses[i] = new_page()))
            return 0;
    c->contexts[0] = list;
    return 1;
}

int xhci_start(struct xhci *c, int vector, interrupt_handler handler)
{
    pci_enable(&c->pci);
    uint64_t address = pci_registers(&c->pci, 0);
    if (!address)
        return failed(c, "the firmware gave it no address", 0);
    c->capabilities = vmm_map_device(address, REGISTERS_SIZE);

    uint32_t v = read32(c->capabilities, CAP_LENGTH);
    uint32_t doorbells = read32(c->capabilities, CAP_DOORBELLS) & ~3u;
    uint32_t runtime = read32(c->capabilities, CAP_RUNTIME) & ~31u;
    if (v == 0xFFFFFFFF || (v & 0xFF) < 0x20 || doorbells + 1024 > REGISTERS_SIZE
        || runtime + 64 > REGISTERS_SIZE)
        return failed(c, "its registers do not answer", v);
    c->version = v >> 16;
    c->operational = c->capabilities + (v & 0xFF);
    c->runtime = c->capabilities + runtime;
    c->doorbells = (volatile uint32_t *)(c->capabilities + doorbells);

    uint32_t params1 = read32(c->capabilities, CAP_PARAMS1);
    uint32_t params3 = read32(c->capabilities, CAP_PARAMS3);
    c->port_count = params1 >> 24;
    c->context_size = params3 & PARAMS3_BIG_CONTEXTS ? 64 : 32;
    size_t ports_size = (size_t)(c->port_count + 1) * sizeof(*c->ports);
    c->ports = kmalloc(ports_size);
    c->port_version = kmalloc(256);
    c->port_slot_type = kmalloc(256);
    if (!c->ports || !c->port_version || !c->port_slot_type)
        return failed(c, "out of memory", 0);
    memset(c->ports, 0, ports_size);
    memset(c->port_version, 0, 256);
    memset(c->port_slot_type, 0, 256);
    read_extended_capabilities(c);

    // L'arrêter, puis le remettre à zéro
    write32(c->operational, OP_COMMAND, read32(c->operational, OP_COMMAND) & ~COMMAND_RUN);
    if (!wait_bits(c->operational, OP_STATUS, STATUS_HALTED, STATUS_HALTED, 500))
        return failed(c, "does not stop", read32(c->operational, OP_STATUS));
    write32(c->operational, OP_COMMAND, COMMAND_RESET);
    clock_wait_ms(2);                   // certains plantent si on les lit trop tôt
    if (!wait_bits(c->operational, OP_COMMAND, COMMAND_RESET, 0, 3000)
        || !wait_bits(c->operational, OP_STATUS, STATUS_NOT_READY, 0, 3000))
        return failed(c, "does not reset", read32(c->operational, OP_STATUS));
    if (!(read32(c->operational, OP_PAGE_SIZE) & 1))
        return failed(c, "does not use 4 KB pages", read32(c->operational, OP_PAGE_SIZE));

    // Ce qu'on partage avec lui
    uint64_t contexts = new_page(), events = new_page(), table = new_page();
    if (!contexts || !events || !table || !ring_init(&c->commands))
        return failed(c, "out of memory", 0);
    if (!(params3 & PARAMS3_64BIT) && (contexts | events | table) >> 32)
        return failed(c, "needs memory below 4 GB", 0);
    c->contexts = phys_to_virt(contexts);
    c->events = phys_to_virt(events);
    c->event_next = 0;
    c->event_cycle = CYCLE;
    if (!give_scratch_memory(c))
        return failed(c, "out of memory", 0);
    uint64_t *segment = phys_to_virt(table);
    segment[0] = events;                // un seul morceau, de RING_SIZE fiches
    segment[1] = RING_SIZE;

    write32(c->operational, OP_CONFIG, params1 & 0xFF);         // tous les slots
    write64(c->operational, OP_CONTEXTS, contexts);
    write64(c->operational, OP_RING, ring_position(&c->commands) | CYCLE);
    write32(c->runtime, RT_TABLE_SIZE, 1);
    write64(c->runtime, RT_DEQUEUE, events);
    write64(c->runtime, RT_TABLE, table);
    write32(c->runtime, RT_MODERATION, MODERATION);
    pci_set_interrupt(&c->pci, vector, handler);
    write32(c->runtime, RT_MANAGEMENT, 3);
    write32(c->operational, OP_COMMAND, COMMAND_RUN | COMMAND_INTERRUPTS);
    if (!wait_bits(c->operational, OP_STATUS, STATUS_HALTED | STATUS_ERROR, 0, 500))
        return failed(c, "does not start", read32(c->operational, OP_STATUS));

    if (params3 & PARAMS3_PORT_POWER)
        for (int p = 1; p <= c->port_count; p++)
            port_write(c, p, PORT_POWER);
    return 1;
}
