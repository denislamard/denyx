// kernel/net/tcp.c : un flot d'octets fiable, au-dessus d'IP qui ne l'est pas
//
// Chaque octet envoyé a un numéro (« sequence number »). Le destinataire dit
// jusqu'où il a tout reçu (« acknowledgment ») et combien il peut encore prendre
// (« window »). Ce qui n'est pas confirmé à temps est renvoyé.
//
// L'en-tête (20 octets, plus des options) :
//   2 + 2   ports de départ et d'arrivée
//   4       numéro du premier octet de ce segment
//   4       numéro du prochain octet attendu de l'autre côté (si ACK)
//   1       longueur de l'en-tête, en mots de 4 octets
//   1       drapeaux : FIN fin, SYN début, RST abandon, PSH, ACK, URG
//   2       place libre chez l'expéditeur (fenêtre), 2 somme de contrôle, 2 urgent
//
// Une connexion commence par trois messages : SYN, SYN+ACK, ACK. Elle finit par un FIN
// dans chaque sens, chacun confirmé. Les états suivent la RFC 793 :
//
//   CLOSED -> SYN_SENT -> ESTABLISHED          celui qui appelle (connect)
//   LISTEN -> SYN_RECEIVED -> ESTABLISHED      celui qui attend (listen, accept)
//   ESTABLISHED -> FIN_WAIT_1 -> FIN_WAIT_2 -> TIME_WAIT     on ferme le premier
//   ESTABLISHED -> CLOSE_WAIT -> LAST_ACK -> CLOSED          l'autre ferme le premier
//
// Simplifications : les segments qui arrivent en avance sont jetés (l'autre les
// renverra), on confirme chaque segment tout de suite, et TIME_WAIT dure 2 secondes au
// lieu de plusieurs minutes.
#include "net/socket.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/random.h"
#include "mm/heap.h"

#define BUFFER_SIZE   65535         // en réception et en émission
#define FIRST_RTO_MS  1000          // délai avant de renvoyer
#define MAX_RTO_MS    30000
#define MAX_TRIES     8             // au-delà, la connexion est perdue
#define MAX_SYN_TRIES 5
#define TIME_WAIT_MS  2000
#define ORPHAN_MS     60000         // FIN_WAIT_2 sans socket : on ne patiente pas plus
#define HEADER        20

enum { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };
enum state {
    CLOSED, LISTEN, SYN_SENT, SYN_RECEIVED, ESTABLISHED, FIN_WAIT_1, FIN_WAIT_2,
    CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT,
};
static const char *const state_names[] = {
    "CLOSED", "LISTEN", "SYN_SENT", "SYN_RECEIVED", "ESTABLISHED", "FIN_WAIT_1",
    "FIN_WAIT_2", "CLOSE_WAIT", "CLOSING", "LAST_ACK", "TIME_WAIT",
};

struct tcp {
    enum state state;
    uint32_t local_address, remote_address;
    uint16_t local_port, remote_port;
    struct socket *socket;          // 0 : le programme l'a fermée, elle finit seule

    // Émission. Le tampon contient les octets à partir de send_unacked.
    uint32_t initial_send;
    uint32_t send_unacked;          // le plus ancien octet non confirmé
    uint32_t send_next;             // le prochain à envoyer
    uint32_t send_window;           // ce que l'autre peut encore recevoir
    uint8_t *send_buffer;
    uint32_t send_start, send_count;
    int fin_wanted;                 // envoyer FIN après le tampon
    int fin_sent;
    int mss;                        // le plus gros segment que l'autre accepte

    // Réception, dans l'ordre
    uint32_t receive_next;          // le prochain octet attendu
    uint8_t *receive_buffer;
    uint32_t receive_start, receive_count;
    uint32_t advertised;            // fenêtre annoncée la dernière fois
    int fin_received;

    // Le temps
    uint64_t timer;                 // quand renvoyer (ou finir TIME_WAIT), 0 = jamais
    uint32_t rto;
    int tries;
    int error;                      // pourquoi elle s'est arrêtée

    // L'écoute : les connexions arrivées, pas encore prises par accept
    struct tcp *listener;           // pour une connexion qui attend accept
    struct tcp *queue;              // dans la file de son listener
    int backlog, waiting;

    struct tcp *next;
};

static struct tcp *all;

static int before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

static void wake(struct tcp *t)
{
    if (t->socket)
        net_wake(&t->socket->changed);
    if (t->listener && t->listener->socket)
        net_wake(&t->listener->socket->changed);
}

// ── Envoyer un segment ──
static uint32_t window_now(const struct tcp *t)
{
    return BUFFER_SIZE - t->receive_count;
}

static void send_segment(struct tcp *t, uint32_t sequence, int flags, const uint8_t *data,
                         int length)
{
    uint8_t segment[MTU - IP_HEADER];
    int header = HEADER + (flags & SYN ? 4 : 0);
    put16(segment, t->local_port);
    put16(segment + 2, t->remote_port);
    put32(segment + 4, sequence);
    put32(segment + 8, flags & ACK ? t->receive_next : 0);
    segment[12] = (uint8_t)(header / 4 << 4);
    segment[13] = (uint8_t)flags;
    t->advertised = window_now(t);
    put16(segment + 14, (uint16_t)t->advertised);
    put32(segment + 16, 0);
    if (flags & SYN) {                  // option : la taille de segment qu'on accepte
        segment[20] = 2;
        segment[21] = 4;
        put16(segment + 22, MTU - IP_HEADER - HEADER);
    }
    memcpy(segment + header, data, (size_t)length);
    uint32_t sum = ipv4_pseudo_header(t->local_address, t->remote_address, PROTOCOL_TCP,
                                      header + length);
    put16(segment + 16, checksum_end(checksum_add(sum, segment, (size_t)(header + length))));
    ipv4_send(t->local_address, t->remote_address, PROTOCOL_TCP, segment, header + length);
}

static void send_ack(struct tcp *t)
{
    send_segment(t, t->send_next, ACK, 0, 0);
}

// Répond RST à un segment qui n'appartient à aucune connexion
static void send_reset(const struct ip_packet *p, const uint8_t *h, int data_length)
{
    struct tcp fake = {
        .local_address = p->destination, .remote_address = p->source,
        .local_port = get16(h + 2), .remote_port = get16(h),
    };
    int flags = h[13];
    if (flags & ACK) {
        send_segment(&fake, get32(h + 8), RST, 0, 0);
    } else {
        fake.receive_next = get32(h + 4) + (uint32_t)data_length + !!(flags & SYN)
                          + !!(flags & FIN);
        send_segment(&fake, 0, RST | ACK, 0, 0);
    }
}

static void start_timer(struct tcp *t)
{
    t->timer = net_ticks_ms() + t->rto;
}

// Envoie ce que la fenêtre de l'autre permet, puis FIN si c'est le moment
static void output(struct tcp *t)
{
    if (t->state != ESTABLISHED && t->state != CLOSE_WAIT && t->state != FIN_WAIT_1
        && t->state != CLOSING && t->state != LAST_ACK)
        return;
    uint8_t data[MTU];
    for (;;) {
        uint32_t in_flight = t->send_next - t->send_unacked;
        uint32_t limit = t->send_count < t->send_window ? t->send_count : t->send_window;
        if (in_flight >= limit)
            break;
        uint32_t length = limit - in_flight;
        if (length > (uint32_t)t->mss)
            length = (uint32_t)t->mss;
        for (uint32_t i = 0; i < length; i++)
            data[i] = t->send_buffer[(t->send_start + in_flight + i) % BUFFER_SIZE];
        int flags = ACK | (in_flight + length == t->send_count ? PSH : 0);
        send_segment(t, t->send_next, flags, data, (int)length);
        t->send_next += length;
        if (!t->timer)
            start_timer(t);
    }
    // FIN prend un numéro, juste après le dernier octet
    uint32_t end = t->send_unacked + t->send_count;
    if (t->fin_wanted && t->send_next == end) {
        send_segment(t, t->send_next, FIN | ACK, 0, 0);
        t->send_next++;
        t->fin_sent = 1;
        if (!t->timer)
            start_timer(t);
    }
}

// ── Créer et détruire ──
static struct tcp *new_tcp(void)
{
    struct tcp *t = kmalloc(sizeof(*t));
    if (!t)
        return 0;
    memset(t, 0, sizeof(*t));
    t->send_buffer = kmalloc(BUFFER_SIZE);
    t->receive_buffer = kmalloc(BUFFER_SIZE);
    if (!t->send_buffer || !t->receive_buffer) {
        kfree(t->send_buffer);
        kfree(t->receive_buffer);
        kfree(t);
        return 0;
    }
    random_fill(&t->initial_send, sizeof(t->initial_send));
    t->send_unacked = t->send_next = t->initial_send;
    t->rto = FIRST_RTO_MS;
    t->mss = 536;                       // la valeur prévue quand l'autre ne dit rien
    t->next = all;
    all = t;
    return t;
}

static void free_tcp(struct tcp *t)
{
    for (struct tcp **p = &all; *p; p = &(*p)->next)
        if (*p == t) {
            *p = t->next;
            break;
        }
    kfree(t->send_buffer);
    kfree(t->receive_buffer);
    kfree(t);
}

// La connexion est finie. Si un programme s'en sert encore, elle reste jusqu'à ce
// qu'il la ferme, pour qu'il lise l'erreur.
static void finish(struct tcp *t, int error)
{
    if (error && !t->error)
        t->error = error;
    t->state = CLOSED;
    t->timer = 0;
    wake(t);
    if (t->listener) {                  // jamais prise par accept
        struct tcp **p = &t->listener->queue;
        while (*p && *p != t)
            p = &(*p)->queue;
        if (*p)
            *p = t->queue;
        t->listener->waiting--;
        t->listener = 0;
    }
    if (!t->socket)
        free_tcp(t);
}

static void enter_time_wait(struct tcp *t)
{
    t->state = TIME_WAIT;
    t->timer = net_ticks_ms() + TIME_WAIT_MS;
    wake(t);
}

// Une connexion qui finit (TIME_WAIT) ne bloque pas le port : un serveur relancé
// aussitôt doit pouvoir le reprendre
static int port_used(uint32_t address, uint16_t port)
{
    for (struct tcp *t = all; t; t = t->next)
        if (t->local_port == port && (!address || !t->local_address || t->local_address == address)
            && t->state != TIME_WAIT && t->state != CLOSED && !t->listener)
            return 1;
    return 0;
}

int tcp_port_used(uint32_t address, uint16_t port)
{
    return port_used(address, port);
}

// ── L'arrivée d'un segment ──
static struct tcp *find(const struct ip_packet *p, uint16_t from, uint16_t to)
{
    struct tcp *listener = 0;
    for (struct tcp *t = all; t; t = t->next) {
        if (t->local_port != to)
            continue;
        if (t->state == LISTEN) {
            if (!t->local_address || t->local_address == p->destination)
                listener = t;
        } else if (t->remote_port == from && t->remote_address == p->source
                   && t->local_address == p->destination)
            return t;
    }
    return listener;
}

static void read_options(struct tcp *t, const uint8_t *h, int header)
{
    for (int at = HEADER; at < header;) {
        int kind = h[at];
        if (kind == 0)
            break;
        if (kind == 1) {
            at++;
            continue;
        }
        int length = at + 1 < header ? h[at + 1] : 0;
        if (length < 2 || at + length > header)
            break;
        if (kind == 2 && length == 4) {
            int mss = get16(h + at + 2);
            int ours = MTU - IP_HEADER - HEADER;
            t->mss = mss < 64 ? 64 : mss > ours ? ours : mss;
        }
        at += length;
    }
}

// Range une connexion arrivée dans la file de son listener
static void queue_on_listener(struct tcp *t)
{
    struct tcp **p = &t->listener->queue;
    while (*p)
        p = &(*p)->queue;
    *p = t;
}

// Un SYN pour une socket en écoute : une connexion naît
static void on_syn(struct tcp *listener, const struct ip_packet *p, const uint8_t *h, int header)
{
    if (listener->waiting >= listener->backlog)
        return;                         // trop d'attente : l'autre réessaiera
    struct tcp *t = new_tcp();
    if (!t)
        return;
    t->state = SYN_RECEIVED;
    t->local_address = p->destination;
    t->remote_address = p->source;
    t->local_port = get16(h + 2);
    t->remote_port = get16(h);
    t->receive_next = get32(h + 4) + 1;
    t->send_window = get16(h + 14);
    read_options(t, h, header);
    t->listener = listener;
    listener->waiting++;
    queue_on_listener(t);
    send_segment(t, t->send_next, SYN | ACK, 0, 0);
    t->send_next++;
    start_timer(t);
}

// Les octets confirmés quittent le tampon d'émission
static void on_ack(struct tcp *t, uint32_t ack)
{
    if (!before(t->send_unacked, ack) || before(t->send_next, ack))
        return;                         // rien de neuf, ou impossible
    uint32_t acked = ack - t->send_unacked;
    if (t->send_unacked == t->initial_send)
        acked--;                        // le SYN avait son numéro
    if (acked > t->send_count)          // le FIN avait aussi le sien
        acked = t->send_count;
    t->send_start = (t->send_start + acked) % BUFFER_SIZE;
    t->send_count -= acked;
    t->send_unacked = ack;
    t->tries = 0;
    t->rto = FIRST_RTO_MS;
    t->timer = 0;
    if (t->send_unacked != t->send_next)
        start_timer(t);
    wake(t);
}

static int fin_acked(const struct tcp *t)
{
    return t->fin_sent && t->send_count == 0 && t->send_unacked == t->send_next;
}

void tcp_receive(const struct ip_packet *p)
{
    if (p->length < HEADER)
        return;
    const uint8_t *h = p->data;
    int header = (h[12] >> 4) * 4;
    if (header < HEADER || header > p->length)
        return;
    uint32_t sum = ipv4_pseudo_header(p->source, p->destination, PROTOCOL_TCP, p->length);
    if (checksum_end(checksum_add(sum, h, (size_t)p->length)) != 0)
        return;
    int flags = h[13], length = p->length - header;
    uint32_t sequence = get32(h + 4), ack = get32(h + 8);
    const uint8_t *data = h + header;
    struct tcp *t = find(p, get16(h), get16(h + 2));

    if (!t || t->state == CLOSED) {
        if (!(flags & RST))
            send_reset(p, h, length);
        return;
    }
    if (t->state == LISTEN) {
        if (flags & RST)
            return;
        if (flags & ACK)
            send_reset(p, h, length);
        else if (flags & SYN)
            on_syn(t, p, h, header);
        return;
    }
    if (t->state == SYN_SENT) {
        if (flags & ACK && ack != t->initial_send + 1) {
            if (!(flags & RST))
                send_reset(p, h, length);
            return;
        }
        if (flags & RST) {
            if (flags & ACK)
                finish(t, ERROR_CONNECTION_REFUSED);
            return;
        }
        if (!(flags & SYN) || !(flags & ACK))
            return;                     // les deux côtés en même temps : pas pris en charge
        t->receive_next = sequence + 1;
        t->send_window = get16(h + 14);
        read_options(t, h, header);
        on_ack(t, ack);
        t->state = ESTABLISHED;
        send_ack(t);
        wake(t);
        return;
    }

    // Les états synchronisés. Le segment doit commencer là où on en est ; ce qu'on a
    // déjà reçu est coupé, ce qui est en avance est jeté.
    if (before(t->receive_next, sequence)) {
        if (!(flags & RST))
            send_ack(t);                // « j'en suis là »
        return;
    }
    uint32_t old = t->receive_next - sequence;
    if (flags & SYN) {
        if (t->state == SYN_RECEIVED && sequence + 1 == t->receive_next)
            send_segment(t, t->initial_send, SYN | ACK, 0, 0);     // notre SYN+ACK perdu
        else
            send_ack(t);
        return;
    }
    uint32_t used = (uint32_t)length + !!(flags & FIN);    // numéros pris par ce segment
    if (used && old >= used) {
        if (!(flags & RST))
            send_ack(t);                // tout est déjà reçu : il n'a pas eu notre ACK
        return;
    }
    if (!used)
        old = 0;                        // un simple ACK, en retard : il compte quand même
    if (flags & RST) {
        // En TIME_WAIT, tout est déjà dit des deux côtés : on l'ignore (RFC 1337)
        if (t->state != TIME_WAIT)
            finish(t, t->state == SYN_RECEIVED ? ERROR_CONNECTION_REFUSED
                                               : ERROR_CONNECTION_RESET);
        return;
    }
    if (!(flags & ACK))
        return;
    if (t->state == SYN_RECEIVED) {
        if (ack != t->initial_send + 1) {
            send_reset(p, h, length);
            return;
        }
        t->state = ESTABLISHED;         // prête pour accept
        wake(t);
    }
    on_ack(t, ack);
    t->send_window = get16(h + 14);
    if (t->state == FIN_WAIT_1 && fin_acked(t))
        t->state = FIN_WAIT_2;
    else if (t->state == CLOSING && fin_acked(t)) {
        enter_time_wait(t);
        return;
    } else if (t->state == LAST_ACK && fin_acked(t)) {
        finish(t, 0);
        return;
    }

    // Les données, dans le tampon de réception
    data += old;
    length -= (int)(old < (uint32_t)length ? old : (uint32_t)length);
    int was_closed_side = t->state == CLOSE_WAIT || t->state == LAST_ACK || t->state == CLOSING
                       || t->state == TIME_WAIT;
    int taken = 0;
    if (length > 0 && !was_closed_side) {
        uint32_t room = BUFFER_SIZE - t->receive_count;
        taken = length < (int)room ? length : (int)room;
        for (int i = 0; i < taken; i++)
            t->receive_buffer[(t->receive_start + t->receive_count + (uint32_t)i) % BUFFER_SIZE]
                = data[i];
        t->receive_count += (uint32_t)taken;
        t->receive_next += (uint32_t)taken;
    }
    int fin = flags & FIN && taken == length && !t->fin_received;
    if (fin) {
        t->receive_next++;
        t->fin_received = 1;
        if (t->state == ESTABLISHED)
            t->state = CLOSE_WAIT;
        else if (t->state == FIN_WAIT_1)
            t->state = CLOSING;
        else if (t->state == FIN_WAIT_2)
            enter_time_wait(t);
    }
    if (length > 0 || fin || (flags & FIN && t->state == TIME_WAIT))
        send_ack(t);
    if (taken || fin)
        wake(t);
    output(t);                          // sa fenêtre a peut-être grandi
}

// ── Le temps ──
void tcp_timer(void)
{
    uint64_t now = net_ticks_ms();
    for (struct tcp *t = all, *next; t; t = next) {
        next = t->next;
        if (!t->timer || now < t->timer)
            continue;
        t->timer = 0;
        if (t->state == TIME_WAIT || (t->state == FIN_WAIT_2 && !t->socket)) {
            finish(t, 0);
            continue;
        }
        if (t->state == FIN_WAIT_2)
            continue;
        int limit = t->state == SYN_SENT || t->state == SYN_RECEIVED ? MAX_SYN_TRIES : MAX_TRIES;
        if (++t->tries > limit) {
            finish(t, ERROR_TIMED_OUT);
            continue;
        }
        t->rto = t->rto * 2 > MAX_RTO_MS ? MAX_RTO_MS : t->rto * 2;
        // On repart du plus ancien octet non confirmé
        if (t->state == SYN_SENT)
            send_segment(t, t->initial_send, SYN, 0, 0);
        else if (t->state == SYN_RECEIVED)
            send_segment(t, t->initial_send, SYN | ACK, 0, 0);
        else {
            t->send_next = t->send_unacked;
            if (!t->send_window && t->send_count)
                t->send_window = 1;     // fenêtre fermée : on sonde avec un octet
            output(t);
        }
        start_timer(t);
    }
    // Une connexion fermée de son côté depuis longtemps
    for (struct tcp *t = all; t; t = t->next)
        if (t->state == FIN_WAIT_2 && !t->socket && !t->timer)
            t->timer = now + ORPHAN_MS;
}

// ── Pour les sockets ──
static int choose_local(struct socket *s, uint32_t to)
{
    if (!s->local_address && !ipv4_route(to, &s->local_address))
        return ERROR_NETWORK_UNREACHABLE;
    if (!s->local_port)
        s->local_port = socket_free_port(PROTOCOL_TCP);
    return 0;
}

int tcp_connect(struct socket *s)
{
    if (s->tcp)
        return s->tcp->state == LISTEN ? ERROR_INVALID : ERROR_CONNECTED;
    uint32_t bound = s->local_address;
    int error = choose_local(s, s->remote_address);
    if (error)
        return error;
    struct tcp *t = new_tcp();
    if (!t)
        return ERROR_NO_MEMORY;
    t->local_address = s->local_address;
    t->local_port = s->local_port;
    t->remote_address = s->remote_address;
    t->remote_port = s->remote_port;
    t->socket = s;
    s->tcp = t;
    t->state = SYN_SENT;
    send_segment(t, t->send_next, SYN, 0, 0);
    t->send_next++;
    start_timer(t);
    while (t->state == SYN_SENT && !error)
        error = net_wait(&s->changed, 0);
    if (!error && t->state != ESTABLISHED && t->state != CLOSE_WAIT)
        error = t->error ? t->error : ERROR_CONNECTION_RESET;
    if (error) {                        // la socket peut réessayer
        s->tcp = 0;
        t->socket = 0;
        if (t->state != CLOSED) {
            t->state = CLOSED;
            t->timer = 0;
        }
        free_tcp(t);
        s->local_address = bound;
    }
    return error;
}

int tcp_listen(struct socket *s, int backlog)
{
    if (s->tcp)
        return s->tcp->state == LISTEN ? 0 : ERROR_CONNECTED;
    if (!s->local_port)
        s->local_port = socket_free_port(PROTOCOL_TCP);
    struct tcp *t = new_tcp();
    if (!t)
        return ERROR_NO_MEMORY;
    t->state = LISTEN;
    t->local_address = s->local_address;
    t->local_port = s->local_port;
    t->backlog = backlog < 1 ? 1 : backlog > 64 ? 64 : backlog;
    t->socket = s;
    s->tcp = t;
    return 0;
}

int tcp_accept(struct socket *s, struct tcp **accepted)
{
    struct tcp *l = s->tcp;
    if (!l || l->state != LISTEN)
        return ERROR_INVALID;
    int error = 0;
    for (;;) {
        struct tcp **p = &l->queue;
        while (*p && (*p)->state == SYN_RECEIVED)
            p = &(*p)->queue;
        if (*p) {
            struct tcp *t = *p;
            *p = t->queue;
            l->waiting--;
            t->listener = 0;
            t->queue = 0;
            *accepted = t;
            return 0;
        }
        if (error)
            return error;
        error = net_wait(&s->changed, s->receive_timeout);
    }
}

void tcp_attach(struct tcp *t, struct socket *s)
{
    t->socket = s;
    s->tcp = t;
    s->local_address = t->local_address;
    s->local_port = t->local_port;
    s->remote_address = t->remote_address;
    s->remote_port = t->remote_port;
}

void tcp_remote(struct tcp *t, uint32_t *address, uint16_t *port)
{
    *address = t->remote_address;
    *port = t->remote_port;
}

// Une connexion finie se lit encore, jusqu'au bout de ce qu'elle a reçu
static int readable_state(const struct tcp *t)
{
    return t->state != LISTEN && t->state != SYN_SENT
        && (t->state != CLOSED || t->receive_count || t->fin_received || t->error);
}

int64_t tcp_read(struct socket *s, void *buffer, uint64_t length)
{
    struct tcp *t = s->tcp;
    uint8_t *out = buffer;
    if (!t || !readable_state(t))
        return t && t->error ? t->error : ERROR_NOT_CONNECTED;
    int error = 0;
    while (!t->receive_count && !t->fin_received && t->state != CLOSED && !s->read_closed
           && !error)
        error = net_wait(&s->changed, s->receive_timeout);
    if (!t->receive_count) {
        if (error)
            return error;
        return t->state == CLOSED && t->error && !t->fin_received ? t->error : 0;
    }
    uint32_t n = length < t->receive_count ? (uint32_t)length : t->receive_count;
    for (uint32_t i = 0; i < n; i++)
        out[i] = t->receive_buffer[(t->receive_start + i) % BUFFER_SIZE];
    t->receive_start = (t->receive_start + n) % BUFFER_SIZE;
    t->receive_count -= n;
    // La place libérée : le dire à l'autre s'il attendait, et s'il peut encore envoyer
    if (t->state != CLOSED && !t->fin_received && window_now(t) - t->advertised >= BUFFER_SIZE / 4)
        send_ack(t);
    return n;
}

// Pour SYS_POLL : ce que tcp_read et tcp_write feraient tout de suite, sans attendre
int tcp_poll(struct socket *s)
{
    struct tcp *t = s->tcp;
    if (!t)
        return POLL_HANGUP;             // jamais connectée
    if (t->state == LISTEN)
        return t->waiting ? POLL_READ : 0;      // accept ne ferait pas attendre
    if (t->state == SYN_SENT)
        return 0;
    int state = 0;
    if (t->receive_count || t->fin_received || t->state == CLOSED || s->read_closed)
        state |= POLL_READ;             // des octets, ou la fin
    if (t->state == CLOSED)
        state |= t->error ? POLL_ERROR | POLL_HANGUP : POLL_HANGUP;
    else if ((t->state == ESTABLISHED || t->state == CLOSE_WAIT) && !s->write_closed
             && !t->fin_wanted && t->send_count < BUFFER_SIZE)
        state |= POLL_WRITE;
    return state;
}

int64_t tcp_write(struct socket *s, const void *buffer, uint64_t length)
{
    struct tcp *t = s->tcp;
    const uint8_t *in = buffer;
    uint64_t done = 0;
    int error = 0;
    if (!t || t->state == LISTEN || t->state == SYN_SENT)
        return ERROR_NOT_CONNECTED;
    while (done < length && !error) {
        if (t->state != ESTABLISHED && t->state != CLOSE_WAIT) {
            error = t->error ? t->error : ERROR_BROKEN_PIPE;
            break;
        }
        if (s->write_closed || t->fin_wanted) {
            error = ERROR_BROKEN_PIPE;
            break;
        }
        uint32_t room = BUFFER_SIZE - t->send_count;
        if (!room) {
            error = net_wait(&s->changed, s->send_timeout);
            continue;
        }
        uint32_t n = length - done < room ? (uint32_t)(length - done) : room;
        for (uint32_t i = 0; i < n; i++)
            t->send_buffer[(t->send_start + t->send_count + i) % BUFFER_SIZE] = in[done + i];
        t->send_count += n;
        done += n;
        output(t);
    }
    return done ? (int64_t)done : error;
}

void tcp_shutdown_write(struct socket *s)
{
    struct tcp *t = s->tcp;
    if (!t || t->fin_wanted)
        return;
    if (t->state == ESTABLISHED || t->state == SYN_RECEIVED) {
        t->fin_wanted = 1;
        t->state = FIN_WAIT_1;
    } else if (t->state == CLOSE_WAIT) {
        t->fin_wanted = 1;
        t->state = LAST_ACK;
    }
    output(t);
}

void tcp_close(struct socket *s)
{
    struct tcp *t = s->tcp;
    if (!t)
        return;
    s->tcp = 0;
    t->socket = 0;
    if (t->state == LISTEN) {
        // Celles qui attendaient accept sont abandonnées
        while (t->queue) {
            struct tcp *c = t->queue;
            send_segment(c, c->send_next, RST | ACK, 0, 0);
            finish(c, 0);
        }
        // Celles qui naissent encore ont t pour listener
        for (struct tcp *c = all, *next; c; c = next) {
            next = c->next;
            if (c->listener == t) {
                c->listener = 0;
                send_segment(c, c->send_next, RST | ACK, 0, 0);
                finish(c, 0);
            }
        }
        free_tcp(t);
        return;
    }
    if (t->state == CLOSED || t->state == SYN_SENT) {
        free_tcp(t);
        return;
    }
    if (t->receive_count) {
        // Des données jamais lues : l'autre doit savoir qu'elles sont perdues
        send_segment(t, t->send_next, RST | ACK, 0, 0);
        free_tcp(t);
        return;
    }
    if (t->state == ESTABLISHED || t->state == CLOSE_WAIT || t->state == SYN_RECEIVED) {
        struct socket fake = { .tcp = t };
        t->socket = &fake;
        tcp_shutdown_write(&fake);
        t->socket = 0;
    }
}

int tcp_describe(char *text, int size)
{
    int n = 0;
    for (struct tcp *t = all; t && n < size - 1; t = t->next) {
        uint32_t a = t->local_address, b = t->remote_address;
        n += format_text(text + n, size - n, "tcp %u.%u.%u.%u:%u %u.%u.%u.%u:%u %s\n",
                         a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255, t->local_port,
                         b >> 24, b >> 16 & 255, b >> 8 & 255, b & 255, t->remote_port,
                         state_names[t->state]);
    }
    return n;
}
