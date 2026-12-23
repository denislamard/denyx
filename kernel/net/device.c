// kernel/net/device.c : les cartes réseau, et le thread qui traite ce qui arrive
//
// Les pilotes reçoivent les trames dans leur propre thread, ou dans celui du
// contrôleur USB. Ils ne font que les copier dans une file : le thread « net » les
// prend une à une et les fait monter dans les protocoles. Il se réveille aussi tous
// les dixièmes de seconde pour ce qui dépend du temps : renvoyer un paquet perdu,
// redemander une adresse...
//
// « lo », la boucle locale, est une carte imaginaire : ce qu'on lui envoie revient
// aussitôt dans la file, comme si on venait de le recevoir. 127.0.0.1 est sur elle.
#include "net/net.h"
#include "arch/x86_64/timer.h"
#include "fs/poll.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "sched/scheduler.h"

#define QUEUE_LIMIT 512                 // trames en attente, au-delà on les perd
#define TIMER_MS    100

// Une trame reçue, ou un changement annoncé par un pilote. Les pilotes ne prennent
// jamais net_lock : le thread « net » le tient parfois longtemps, en attendant qu'un
// pilote USB envoie une trame. Ils passent donc par la même file que les trames.
enum { FRAME, EVENT_ADD, EVENT_REMOVE, EVENT_LINK_UP, EVENT_LINK_DOWN };

struct frame {
    struct frame *next;
    struct net_device *device;
    int kind, length;
    uint8_t data[];
};

struct mutex net_lock;
struct net_device *net_devices;
int net_started;                        // le démarrage a affiché les cartes
static int adds_waiting;                // net_add fait, mais pas encore dans la liste

static struct spinlock queue_lock;      // protège la file et ce qui suit
static struct frame *first, *last;
static int queued;
static struct thread_queue net_thread;  // le thread « net », quand il dort

static struct spinlock wait_lock;       // voir net_wait

uint64_t net_ticks_ms(void)
{
    return timer_ticks() * 1000 / TIMER_HZ;
}

// ── La somme de contrôle ──
uint32_t checksum_add(uint32_t sum, const void *data, size_t length)
{
    const uint8_t *p = data;
    for (; length >= 2; p += 2, length -= 2)
        sum += (uint32_t)(p[0] << 8 | p[1]);
    if (length)                         // un octet seul : comme suivi d'un zéro
        sum += (uint32_t)p[0] << 8;
    return sum;
}

uint16_t checksum_end(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

// ── Attendre ──
// On prend wait_lock avant de rendre net_lock. Celui qui veut nous réveiller doit
// d'abord avoir net_lock (pour changer ce qu'on attend), puis wait_lock : il ne peut
// donc pas le faire entre les deux, et le réveil n'est jamais perdu.
int net_wait(struct thread_queue *q, uint32_t ms)
{
    uint64_t end = ms ? net_ticks_ms() + ms : 0;
    uint64_t flags = spin_lock(&wait_lock);
    mutex_unlock(&net_lock);
    int error = ms ? wait_or_interrupt_ms(q, &wait_lock, ms) : wait_or_interrupt(q, &wait_lock);
    spin_unlock(&wait_lock, flags);
    mutex_lock(&net_lock);
    if (!error && end && net_ticks_ms() >= end)
        error = ERROR_TIMED_OUT;
    return error;
}

void net_wake(struct thread_queue *q)
{
    uint64_t flags = spin_lock(&wait_lock);
    wake_all(q);
    spin_unlock(&wait_lock, flags);
    poll_notify();                      // et ceux qui surveillent plusieurs fichiers
}

// ── La file ──
// Ajoute à la file. Une trame est perdue si la file est trop longue, pas un événement.
static void push(struct frame *f)
{
    uint64_t flags = spin_lock(&queue_lock);
    if (f->kind == FRAME && queued >= QUEUE_LIMIT) {
        f->device->dropped++;
        spin_unlock(&queue_lock, flags);
        kfree(f);
        return;
    }
    f->next = 0;
    if (last)
        last->next = f;
    else
        first = f;
    last = f;
    queued += f->kind == FRAME;
    wake_one(&net_thread);
    spin_unlock(&queue_lock, flags);
}

static struct frame *new_frame(struct net_device *d, int kind, int length)
{
    struct frame *f = kmalloc(sizeof(*f) + (size_t)length);
    if (f) {
        f->device = d;
        f->kind = kind;
        f->length = length;
    }
    return f;
}

void net_receive(struct net_device *d, const void *data, int length)
{
    if (length < ETHERNET_HEADER || length > MAX_FRAME + 4 || d->gone)
        return;
    struct frame *f = new_frame(d, FRAME, length);
    if (!f) {
        d->dropped++;
        return;
    }
    memcpy(f->data, data, (size_t)length);
    push(f);
}

static void post(struct net_device *d, int kind)
{
    struct frame *f = new_frame(d, kind, 0);
    if (f)
        push(f);
    else
        kprintf("%s: out of memory\n", d->name);
}

void net_add(struct net_device *d)
{
    __atomic_add_fetch(&adds_waiting, 1, __ATOMIC_RELEASE);
    post(d, EVENT_ADD);
}

void net_remove(struct net_device *d)
{
    __atomic_store_n(&d->gone, 1, __ATOMIC_RELEASE);
    post(d, EVENT_REMOVE);
}

void net_link_changed(struct net_device *d, int link)
{
    post(d, link ? EVENT_LINK_UP : EVENT_LINK_DOWN);
}

static struct frame *take_frame(uint32_t wait_ms)
{
    uint64_t flags = spin_lock(&queue_lock);
    if (!first && wait_ms)
        wait_on_ms(&net_thread, &queue_lock, wait_ms);
    struct frame *f = first;
    if (f) {
        first = f->next;
        if (!first)
            last = 0;
        queued -= f->kind == FRAME;
    }
    spin_unlock(&queue_lock, flags);
    return f;
}

// ── Les événements des pilotes, sous net_lock ──
// Une carte qui a un câble demande une adresse ; sans câble, elle oublie la sienne
static void set_link(struct net_device *d, int link)
{
    d->link = link;
    if (link && !d->address)
        dhcp_start(d);
    else if (!link) {
        dhcp_stop(d);
        arp_forget(d);
    }
}

struct net_device *net_find(const char *name)
{
    for (struct net_device *d = net_devices; d; d = d->next)
        if (string_equal(d->name, name))
            return d;
    return 0;
}

// « usbnet » devient « usbnet0 », ou le premier numéro libre
static void choose_name(struct net_device *d)
{
    size_t length = string_length(d->name);
    if (!length || (d->name[length - 1] >= '0' && d->name[length - 1] <= '9') || length > 6)
        return;
    for (int n = 0; n < 100; n++) {
        format_text(d->name + length, (int)(sizeof(d->name) - length), "%d", n);
        if (!net_find(d->name))
            return;
    }
}

static void add(struct net_device *d)
{
    choose_name(d);
    struct net_device **p = &net_devices;
    while (*p)
        p = &(*p)->next;
    *p = d;
    d->next = 0;
    if (net_started)
        kprintf("%s: %s, %02x:%02x:%02x:%02x:%02x:%02x\n", d->name, d->driver, d->mac[0],
                d->mac[1], d->mac[2], d->mac[3], d->mac[4], d->mac[5]);
    if (d->link)
        set_link(d, 1);
    __atomic_sub_fetch(&adds_waiting, 1, __ATOMIC_RELEASE);
}

static void remove(struct net_device *d)
{
    dhcp_stop(d);
    arp_forget(d);
    for (struct net_device **p = &net_devices; *p; p = &(*p)->next)
        if (*p == d) {
            *p = d->next;
            break;
        }
    if (net_started)
        kprintf("%s: unplugged\n", d->name);
    if (d->release)
        d->release(d);
}

static void handle(struct frame *f)
{
    struct net_device *d = f->device;
    if (f->kind == FRAME && !d->gone) {
        d->received++;
        d->received_bytes += (uint64_t)f->length;
        ethernet_receive(d, f->data, f->length);
    } else if (f->kind == EVENT_ADD)
        add(d);
    else if (f->kind == EVENT_REMOVE)
        remove(d);
    else if (f->kind != FRAME && !d->gone)
        set_link(d, f->kind == EVENT_LINK_UP);
}

static void serve(void *argument)
{
    (void)argument;
    uint64_t next_timer = net_ticks_ms() + TIMER_MS;
    for (;;) {
        uint64_t now = net_ticks_ms();
        struct frame *f = take_frame(now < next_timer ? (uint32_t)(next_timer - now) : 0);
        mutex_lock(&net_lock);
        if (f)
            handle(f);
        if (net_ticks_ms() >= next_timer) {
            next_timer = net_ticks_ms() + TIMER_MS;
            arp_timer();
            dhcp_timer();
            tcp_timer();
        }
        mutex_unlock(&net_lock);
        kfree(f);
    }
}

// ── Les cartes ──
static int loopback_send(struct net_device *d, const void *frame, int length)
{
    net_receive(d, frame, length);
    return 0;
}

static struct net_device loopback = {
    .name = "lo", .driver = "loop", .loopback = 1, .link = 1, .send = loopback_send,
    .address = IP(127, 0, 0, 1), .netmask = IP(255, 0, 0, 0),
};

// Les cartes ajoutées avant (l'USB démarre plus tôt) attendent dans la file
void net_init(void)
{
    mutex_lock(&net_lock);
    loopback.next = net_devices;
    net_devices = &loopback;
    mutex_unlock(&net_lock);
    thread_create("net", serve, 0);
}

static int ip_text(char *text, int size, uint32_t a)
{
    return format_text(text, size, "%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255);
}

// 255.255.255.0 : 24 bits à 1
int net_prefix_length(uint32_t mask)
{
    int n = 0;
    for (; mask; mask <<= 1)
        n++;
    return n;
}

// « eth0 igb 52:54:00:12:34:56 up 10.0.2.15/24 10.0.2.2 10.0.2.3 dhcp 12 34 ... »
int net_describe(char *text, int size)
{
    int n = 0;
    mutex_lock(&net_lock);
    for (struct net_device *d = net_devices; d && n < size - 1; d = d->next) {
        if (d->gone)
            continue;
        char address[16], gateway[16], dns[16];
        ip_text(address, sizeof(address), d->address);
        ip_text(gateway, sizeof(gateway), d->gateway);
        ip_text(dns, sizeof(dns), d->dns);
        n += format_text(text + n, size - n,
                         "%s %s %02x:%02x:%02x:%02x:%02x:%02x %s %s/%d %s %s %s %lu %lu %lu %lu %lu\n",
                         d->name, d->driver, d->mac[0], d->mac[1], d->mac[2], d->mac[3],
                         d->mac[4], d->mac[5], d->link ? "up" : "down", address,
                         net_prefix_length(d->netmask), gateway, dns,
                         d->dhcp == DHCP_OFF ? "static" : "dhcp", d->received, d->sent,
                         d->received_bytes, d->sent_bytes, d->dropped);
    }
    mutex_unlock(&net_lock);
    return n;
}

// Attend que les cartes branchées aient une adresse, `ms` au plus
void net_wait_addresses(uint32_t ms)
{
    for (uint32_t waited = 0; waited < ms; waited += 50) {
        // Une carte annoncée par net_add n'est ajoutée que par le fil du réseau :
        // sans l'attendre, la liste pourrait encore être vide
        int missing = __atomic_load_n(&adds_waiting, __ATOMIC_ACQUIRE);
        mutex_lock(&net_lock);
        for (struct net_device *d = net_devices; d; d = d->next)
            missing += !d->loopback && !d->gone && d->link && !d->address;
        mutex_unlock(&net_lock);
        if (!missing)
            return;
        thread_sleep_ms(50);
    }
}

void net_print(void)
{
    int count = 0;
    mutex_lock(&net_lock);
    for (struct net_device *d = net_devices; d; d = d->next) {
        if (d->loopback || d->gone)
            continue;
        char address[16];
        ip_text(address, sizeof(address), d->address);
        kprintf("  %s (%s) %02x:%02x:%02x:%02x:%02x:%02x, %s", d->name, d->driver, d->mac[0],
                d->mac[1], d->mac[2], d->mac[3], d->mac[4], d->mac[5],
                d->link ? "link up" : "no link");
        if (d->address)
            kprintf(", %s/%d", address, net_prefix_length(d->netmask));
        else if (d->link)
            kprintf(", waiting for an address");
        kprintf("\n");
        count++;
    }
    net_started = 1;
    mutex_unlock(&net_lock);
    if (!count)
        kprintf("  no network card found\n");
}
