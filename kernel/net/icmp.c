// kernel/net/icmp.c : les messages de service d'IP, dont ceux de ping
//
// Un message ICMP commence par 4 octets : son type, un code, une somme de contrôle.
//   type 8, « echo »          réponds-moi : on renvoie le même message en type 0
//   type 0, « echo reply »    la réponse : pour le programme ping qui l'attend
//   type 3, « injoignable »   code 3 : ce port est fermé
// Un écho a ensuite un numéro (celui du programme) et un numéro d'ordre.
//
// Comme sous Linux, ping n'a pas besoin d'être root : il ouvre une socket
// SOCKET_DATAGRAM + PROTOCOL_ICMP. Le noyau remplace le numéro de l'écho par celui de
// la socket, et ne lui donne que les réponses qui portent ce numéro.
#include "net/socket.h"
#include "lib/memory.h"

enum { ECHO_REPLY = 0, UNREACHABLE = 3, ECHO = 8 };

static void send_icmp(uint32_t to, uint8_t *message, int length)
{
    put16(message + 2, 0);
    put16(message + 2, checksum_end(checksum_add(0, message, (size_t)length)));
    ipv4_send(0, to, PROTOCOL_ICMP, message, length);
}

void icmp_receive(const struct ip_packet *p)
{
    if (p->length < 8 || checksum_end(checksum_add(0, p->data, (size_t)p->length)) != 0)
        return;
    int type = p->data[0];
    if (type == ECHO) {
        uint8_t reply[MTU];
        if (p->length > MTU - IP_HEADER)
            return;
        memcpy(reply, p->data, (size_t)p->length);
        reply[0] = ECHO_REPLY;
        send_icmp(p->source, reply, p->length);
    } else if (type == ECHO_REPLY) {
        uint16_t id = get16(p->data + 4);
        for (struct socket *s = all_sockets; s; s = s->next)
            if (s->protocol == PROTOCOL_ICMP && s->local_port == id)
                socket_deliver(s, p->source, 0, p->data, p->length);
    } else if (type == UNREACHABLE && p->length >= 8 + IP_HEADER + 8) {
        // Il contient le début de notre paquet : on retrouve la socket qui l'a envoyé
        const uint8_t *ours = p->data + 8;
        int header = (ours[0] & 15) * 4;
        if (ours[9] != PROTOCOL_UDP || p->length < 8 + header + 4)
            return;
        uint16_t from_port = get16(ours + header), to_port = get16(ours + header + 2);
        for (struct socket *s = all_sockets; s; s = s->next)
            if (s->protocol == PROTOCOL_UDP && s->local_port == from_port && s->connected
                && s->remote_port == to_port && s->remote_address == get32(ours + 16)) {
                s->error = p->data[1] == 3 ? ERROR_CONNECTION_REFUSED : ERROR_HOST_UNREACHABLE;
                net_wake(&s->changed);
            }
    }
}

// Prévient l'expéditeur que personne n'attend ce paquet ici
void icmp_unreachable(const struct ip_packet *p, int code)
{
    uint8_t message[8 + 60 + 8];
    int header = (p->header[0] & 15) * 4, copied = header + (p->length < 8 ? p->length : 8);
    memset(message, 0, 8);
    message[0] = UNREACHABLE;
    message[1] = (uint8_t)code;
    memcpy(message + 8, p->header, (size_t)copied);
    send_icmp(p->source, message, 8 + copied);
}

// Envoyé par ping, à travers sa socket
int icmp_send(struct socket *s, uint32_t to, const uint8_t *data, int length)
{
    uint8_t message[MTU];
    if (length < 8 || data[0] != ECHO || data[1] != 0)
        return ERROR_INVALID;               // seulement des échos
    if (length > MTU - IP_HEADER)
        return ERROR_MESSAGE_TOO_BIG;
    memcpy(message, data, (size_t)length);
    put16(message + 4, s->local_port);
    put16(message + 2, 0);
    put16(message + 2, checksum_end(checksum_add(0, message, (size_t)length)));
    return ipv4_send(s->local_address, to, PROTOCOL_ICMP, message, length);
}
