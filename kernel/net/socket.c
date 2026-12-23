// kernel/net/socket.c : les sockets, vues comme des fichiers ouverts
//
// Une socket est un nœud de type NODE_SOCKET, sans nom dans l'arborescence, comme un
// tube. read et write deviennent recevoir et envoyer ; le dernier close la ferme.
// Tout ici se fait sous net_lock.
#include "net/socket.h"
#include "fs/rights.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/random.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "proc/identity.h"

#define FIRST_FREE_PORT 49152       // les ports donnés au hasard
#define FIRST_FREE_ECHO 1

struct socket *all_sockets;

static struct socket *of(struct node *n)
{
    return n && n->type == NODE_SOCKET ? n->data : 0;
}

// ── Les messages reçus ──
void socket_deliver(struct socket *s, uint32_t address, uint16_t port, const void *data,
                    int length)
{
    if (s->read_closed || s->queued + length > DATAGRAM_LIMIT)
        return;
    struct datagram *d = kmalloc(sizeof(*d) + (size_t)length);
    if (!d)
        return;
    d->next = 0;
    d->address = address;
    d->port = port;
    d->length = length;
    memcpy(d->data, data, (size_t)length);
    if (s->last)
        s->last->next = d;
    else
        s->first = d;
    s->last = d;
    s->queued += length;
    net_wake(&s->changed);
}

// ── Les ports ──
int socket_port_used(int protocol, uint32_t address, uint16_t port)
{
    if (protocol == PROTOCOL_TCP && tcp_port_used(address, port))
        return 1;
    for (struct socket *s = all_sockets; s; s = s->next)
        if (s->protocol == protocol && s->local_port == port
            && (protocol != PROTOCOL_TCP || !s->tcp)
            && (!address || !s->local_address || s->local_address == address))
            return 1;
    return 0;
}

uint16_t socket_free_port(int protocol)
{
    int first = protocol == PROTOCOL_ICMP ? FIRST_FREE_ECHO : FIRST_FREE_PORT;
    uint16_t start;
    random_fill(&start, sizeof(start));
    int count = 65536 - first;
    for (int i = 0; i < count; i++) {
        uint16_t port = (uint16_t)(first + (start + i) % count);
        if (!socket_port_used(protocol, 0, port))
            return port;
    }
    return 0;
}

// ── Les adresses des programmes ──
static void to_user(struct socket_address *a, uint32_t address, uint16_t port)
{
    memset(a, 0, sizeof(*a));
    a->family = FAMILY_INET;
    a->port = swap16(port);
    a->address = swap32(address);
}

static int from_user(const struct socket_address *a, uint32_t *address, uint16_t *port)
{
    if (a->family != FAMILY_INET)
        return ERROR_NO_PROTOCOL;
    *address = swap32(a->address);
    *port = swap16(a->port);
    return 0;
}

// ── Les opérations du nœud ──
static int64_t receive(struct socket *s, void *buffer, uint64_t length, uint32_t *address,
                       uint16_t *port)
{
    if (s->type == SOCKET_STREAM) {
        if (s->tcp)
            tcp_remote(s->tcp, address, port);
        return tcp_read(s, buffer, length);
    }
    int error = 0;
    while (!s->first && !s->error && !s->read_closed && !error)
        error = net_wait(&s->changed, s->receive_timeout);
    if (s->error) {
        error = s->error;
        s->error = 0;
        return error;
    }
    struct datagram *d = s->first;
    if (!d)
        return s->read_closed ? 0 : error;
    s->first = d->next;
    if (!s->first)
        s->last = 0;
    s->queued -= d->length;
    // Un message trop long pour le tampon est coupé, comme sous Linux
    uint64_t n = length < (uint64_t)d->length ? length : (uint64_t)d->length;
    memcpy(buffer, d->data, n);
    *address = d->address;
    *port = d->port;
    kfree(d);
    return (int64_t)n;
}

static int64_t send(struct socket *s, const void *data, uint64_t length, uint32_t to,
                    uint16_t port)
{
    if (s->write_closed)
        return ERROR_BROKEN_PIPE;
    if (s->type == SOCKET_STREAM)
        return tcp_write(s, data, length);
    if (length > MTU)
        return ERROR_MESSAGE_TOO_BIG;
    if (!s->local_port && !(s->local_port = socket_free_port(s->protocol)))
        return ERROR_ADDRESS_IN_USE;
    int error = s->protocol == PROTOCOL_ICMP ? icmp_send(s, to, data, (int)length)
                                             : udp_send(s, to, port, data, (int)length);
    return error ? error : (int64_t)length;
}

static int64_t node_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    (void)offset;
    uint32_t address;
    uint16_t port;
    mutex_lock(&net_lock);
    int64_t result = receive(of(n), buffer, count, &address, &port);
    mutex_unlock(&net_lock);
    return result;
}

static int64_t node_write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    (void)offset;
    struct socket *s = of(n);
    mutex_lock(&net_lock);
    int64_t result = s->type == SOCKET_STREAM || s->connected
                   ? send(s, buffer, count, s->remote_address, s->remote_port)
                   : ERROR_NOT_CONNECTED;
    mutex_unlock(&net_lock);
    return result;
}

static void release(struct node *n)
{
    struct socket *s = of(n);
    mutex_lock(&net_lock);
    tcp_close(s);
    for (struct socket **p = &all_sockets; *p; p = &(*p)->next)
        if (*p == s) {
            *p = s->next;
            break;
        }
    while (s->first) {
        struct datagram *d = s->first;
        s->first = d->next;
        kfree(d);
    }
    mutex_unlock(&net_lock);
    kfree(s);
}

static void info(struct node *n, struct file_info *i)
{
    (void)n;
    i->mode = 0600;
}

// Pour SYS_POLL. Un message UDP part toujours tout de suite.
static int node_poll(struct node *n)
{
    struct socket *s = of(n);
    mutex_lock(&net_lock);
    int state = s->type == SOCKET_STREAM ? tcp_poll(s)
              : POLL_WRITE | (s->first || s->error || s->read_closed ? POLL_READ : 0);
    mutex_unlock(&net_lock);
    return state;
}

static const struct node_operations operations = {
    .read = node_read, .write = node_write, .release = release, .info = info,
    .poll = node_poll,
};

// ── Les appels système ──
static struct socket *new_socket(int type, int protocol)
{
    struct socket *s = kmalloc(sizeof(*s));
    if (!s)
        return 0;
    memset(s, 0, sizeof(*s));
    s->node = (struct node){ .operations = &operations, .type = NODE_SOCKET, .references = 1,
                             .data = s, .uid = identity_current()->uid,
                             .gid = identity_current()->gid };
    s->type = type;
    s->protocol = protocol;
    mutex_lock(&net_lock);
    s->next = all_sockets;
    all_sockets = s;
    mutex_unlock(&net_lock);
    return s;
}

int socket_open(struct file_table *t, int family, int type, int protocol)
{
    if (family != FAMILY_INET)
        return ERROR_NO_PROTOCOL;
    if (type == SOCKET_STREAM && (protocol == PROTOCOL_ANY || protocol == PROTOCOL_TCP))
        protocol = PROTOCOL_TCP;
    else if (type == SOCKET_DATAGRAM && (protocol == PROTOCOL_ANY || protocol == PROTOCOL_UDP))
        protocol = PROTOCOL_UDP;
    else if (type != SOCKET_DATAGRAM || protocol != PROTOCOL_ICMP)
        return ERROR_NO_PROTOCOL;
    struct socket *s = new_socket(type, protocol);
    return s ? file_add(t, &s->node, OPEN_READ_WRITE) : ERROR_NO_MEMORY;
}

int socket_bind(struct node *n, const struct socket_address *a)
{
    struct socket *s = of(n);
    uint32_t address;
    uint16_t port;
    if (!s)
        return ERROR_NOT_SOCKET;
    int error = from_user(a, &address, &port);
    if (error)
        return error;
    if (port && port < 1024 && s->protocol != PROTOCOL_ICMP && identity_current()->uid)
        return ERROR_DENIED;            // les ports des services : réservés à root
    mutex_lock(&net_lock);
    if (s->local_port || s->tcp)
        error = ERROR_INVALID;
    else if (address && !ipv4_is_local(address))
        error = ERROR_NO_ADDRESS;
    else if (port && socket_port_used(s->protocol, address, port))
        error = ERROR_ADDRESS_IN_USE;
    else if (!port && !(port = socket_free_port(s->protocol)))
        error = ERROR_ADDRESS_IN_USE;
    if (!error) {
        s->local_address = address;
        s->local_port = port;
    }
    mutex_unlock(&net_lock);
    return error;
}

int socket_connect(struct node *n, const struct socket_address *a)
{
    struct socket *s = of(n);
    uint32_t address;
    uint16_t port;
    if (!s)
        return ERROR_NOT_SOCKET;
    int error = from_user(a, &address, &port);
    if (error)
        return error;
    mutex_lock(&net_lock);
    if (!address)
        address = IP(127, 0, 0, 1);     // comme Linux : « n'importe laquelle » = nous
    s->remote_address = address;
    s->remote_port = port;
    if (s->type == SOCKET_STREAM)
        error = port ? tcp_connect(s) : ERROR_INVALID;
    else {
        s->connected = 1;
        if (!s->local_address && !ipv4_route(address, &s->local_address))
            error = ERROR_NETWORK_UNREACHABLE;
        else if (!s->local_port && !(s->local_port = socket_free_port(s->protocol)))
            error = ERROR_ADDRESS_IN_USE;
    }
    mutex_unlock(&net_lock);
    return error;
}

int socket_listen(struct node *n, int backlog)
{
    struct socket *s = of(n);
    if (!s)
        return ERROR_NOT_SOCKET;
    if (s->type != SOCKET_STREAM)
        return ERROR_INVALID;
    mutex_lock(&net_lock);
    int error = tcp_listen(s, backlog);
    mutex_unlock(&net_lock);
    return error;
}

int socket_accept(struct file_table *t, struct node *n, struct socket_address *from)
{
    struct socket *s = of(n), *c;
    struct tcp *accepted;
    if (!s)
        return ERROR_NOT_SOCKET;
    if (s->type != SOCKET_STREAM)
        return ERROR_INVALID;
    if (!(c = new_socket(SOCKET_STREAM, PROTOCOL_TCP)))
        return ERROR_NO_MEMORY;
    mutex_lock(&net_lock);
    int error = tcp_accept(s, &accepted);
    if (!error) {
        tcp_attach(accepted, c);
        to_user(from, c->remote_address, c->remote_port);
    }
    mutex_unlock(&net_lock);
    if (error) {
        node_put(&c->node);
        return error;
    }
    return file_add(t, &c->node, OPEN_READ_WRITE);
}

int64_t socket_send_to(struct node *n, const void *data, uint64_t length,
                       const struct socket_address *to)
{
    struct socket *s = of(n);
    uint32_t address;
    uint16_t port;
    if (!s)
        return ERROR_NOT_SOCKET;
    if (!to || s->type == SOCKET_STREAM)
        return node_write(n, data, 0, length);
    int error = from_user(to, &address, &port);
    if (error)
        return error;
    mutex_lock(&net_lock);
    int64_t result = send(s, data, length, address, port);
    mutex_unlock(&net_lock);
    return result;
}

int64_t socket_receive_from(struct node *n, void *data, uint64_t length,
                            struct socket_address *from)
{
    struct socket *s = of(n);
    uint32_t address = 0;
    uint16_t port = 0;
    if (!s)
        return ERROR_NOT_SOCKET;
    mutex_lock(&net_lock);
    int64_t result = receive(s, data, length, &address, &port);
    mutex_unlock(&net_lock);
    to_user(from, address, port);
    return result;
}

int socket_shutdown(struct node *n, int how)
{
    struct socket *s = of(n);
    if (!s)
        return ERROR_NOT_SOCKET;
    if (how < SHUTDOWN_READ || how > SHUTDOWN_BOTH)
        return ERROR_INVALID;
    mutex_lock(&net_lock);
    if (how != SHUTDOWN_WRITE)
        s->read_closed = 1;
    if (how != SHUTDOWN_READ) {
        s->write_closed = 1;
        if (s->type == SOCKET_STREAM)
            tcp_shutdown_write(s);
    }
    net_wake(&s->changed);
    mutex_unlock(&net_lock);
    return 0;
}

int socket_name(struct node *n, struct socket_address *a, int peer)
{
    struct socket *s = of(n);
    if (!s)
        return ERROR_NOT_SOCKET;
    mutex_lock(&net_lock);
    int error = peer && !s->connected && !s->tcp ? ERROR_NOT_CONNECTED : 0;
    to_user(a, peer ? s->remote_address : s->local_address, peer ? s->remote_port : s->local_port);
    mutex_unlock(&net_lock);
    return error;
}

int socket_set_option(struct node *n, int level, int name, const void *value, int length)
{
    struct socket *s = of(n);
    if (!s)
        return ERROR_NOT_SOCKET;
    if (level != OPTION_SOCKET)
        return ERROR_INVALID;
    if (name == OPTION_REUSE_ADDRESS || name == OPTION_BROADCAST)
        return length == 4 ? 0 : ERROR_INVALID;
    if (name != OPTION_RECEIVE_TIMEOUT && name != OPTION_SEND_TIMEOUT)
        return ERROR_INVALID;
    const struct time_value *t = value;
    if (length != sizeof(*t) || t->seconds < 0 || t->seconds > 86400 || t->microseconds < 0
        || t->microseconds >= 1000000)
        return ERROR_INVALID;
    uint32_t ms = (uint32_t)(t->seconds * 1000 + (t->microseconds + 999) / 1000);
    if (name == OPTION_RECEIVE_TIMEOUT)
        s->receive_timeout = ms;
    else
        s->send_timeout = ms;
    return 0;
}

// « udp 0.0.0.0:68 0.0.0.0:0 », puis les connexions TCP
int socket_describe(char *text, int size)
{
    static const char *const names[] = { [PROTOCOL_ICMP] = "icmp", [PROTOCOL_UDP] = "udp" };
    int n = 0;
    mutex_lock(&net_lock);
    for (struct socket *s = all_sockets; s && n < size - 1; s = s->next) {
        if (s->protocol == PROTOCOL_TCP)
            continue;
        uint32_t a = s->local_address, b = s->remote_address;
        n += format_text(text + n, size - n, "%s %u.%u.%u.%u:%u %u.%u.%u.%u:%u\n",
                         names[s->protocol], a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255,
                         s->local_port, b >> 24, b >> 16 & 255, b >> 8 & 255, b & 255,
                         s->remote_port);
    }
    if (n < size - 1)
        n += tcp_describe(text + n, size - n);
    mutex_unlock(&net_lock);
    return n;
}

// ── La configuration des cartes ──
static void describe_device(const struct net_device *d, struct interface_info *i)
{
    memset(i, 0, sizeof(*i));
    memcpy(i->name, d->name, sizeof(i->name));
    for (size_t k = 0; d->driver && d->driver[k] && k < sizeof(i->driver) - 1; k++)
        i->driver[k] = d->driver[k];
    memcpy(i->mac, d->mac, 6);
    i->link = (uint8_t)d->link;
    i->dhcp = d->dhcp != DHCP_OFF;
    i->address = swap32(d->address);
    i->netmask = swap32(d->netmask);
    i->gateway = swap32(d->gateway);
    i->dns = swap32(d->dns);
    i->mtu = MTU;
    i->received = d->received;
    i->sent = d->sent;
    i->received_bytes = d->received_bytes;
    i->sent_bytes = d->sent_bytes;
    i->dropped = d->dropped;
}

int network_call(int action, uint64_t index, struct interface_info *i)
{
    if (action != NETWORK_GET && identity_current()->uid)
        return ERROR_NOT_PERMITTED;
    int result = 0;
    mutex_lock(&net_lock);
    if (action == NETWORK_GET) {
        struct net_device *d = net_devices;
        for (uint64_t k = 0; d; d = d->next)
            if (!d->gone && k++ == index)
                break;
        if (d)
            describe_device(d, i);
        result = d != 0;
    } else {
        char name[sizeof(i->name) + 1] = { 0 };
        memcpy(name, i->name, sizeof(i->name));
        struct net_device *d = net_find(name);
        if (!d || d->gone)
            result = ERROR_NO_DEVICE;
        else if (d->loopback)
            result = ERROR_INVALID;
        else if (action == NETWORK_DHCP) {
            d->address = d->netmask = d->gateway = d->dns = 0;
            arp_forget(d);
            dhcp_start(d);
        } else if (action == NETWORK_SET) {
            uint32_t mask = swap32(i->netmask);
            if (mask && (~mask & (~mask + 1)))   // des 1 puis des 0, sinon ce n'est pas un masque
                result = ERROR_INVALID;
            else {
                dhcp_stop(d);
                arp_forget(d);
                d->address = swap32(i->address);
                d->netmask = mask;
                d->gateway = swap32(i->gateway);
                d->dns = swap32(i->dns);
            }
        } else
            result = ERROR_INVALID;
    }
    mutex_unlock(&net_lock);
    return result;
}
