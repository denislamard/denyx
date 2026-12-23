// ssh : le transport, c'est-à-dire tout ce qui rend la connexion sûre (RFC 4253)
//
// 1. Les deux côtés s'annoncent, par une ligne de texte : « SSH-2.0-... ».
// 2. Chacun envoie la liste des algorithmes qu'il connaît (KEXINIT) : pour chaque
//    usage, on prend le premier de notre liste que le serveur connaît aussi.
// 3. L'échange des clés (Diffie-Hellman sur une courbe) : chacun tire un nombre secret
//    et n'en envoie qu'une image, d'où l'on ne peut pas revenir au secret. Avec son
//    secret et l'image reçue, chacun calcule le même nombre K, que personne d'autre ne
//    peut calculer, même en ayant tout vu passer.
// 4. Le serveur signe un résumé H de tout ce qui précède : il prouve ainsi qui il est
//    (hostkey.c, known.c), et que personne n'a rien changé en route.
// 5. De K et de H, les deux côtés tirent les mêmes clés. À partir du message NEWKEYS,
//    tout est chiffré, et chaque paquet porte un sceau qui le protège de toute
//    modification.
//
// Un paquet : 4 octets de longueur, 1 octet qui dit combien d'octets de bourrage il y
// a, le message, le bourrage (au hasard, pour tomber sur un multiple de la taille des
// blocs), puis le sceau. Chaque paquet a un numéro, compté des deux côtés sans jamais
// être envoyé : il entre dans le sceau, si bien qu'un paquet rejoué, supprimé ou
// déplacé se voit aussitôt.
//
// Deux chiffrements, au choix du serveur :
//   chacha20-poly1305@openssh.com   ChaCha20 chiffre, Poly1305 scelle. Celui d'OpenSSH
//                                   depuis 2014, et notre préféré.
//   aes128/192/256-ctr              AES chiffre, HMAC-SHA2 scelle : pour les serveurs
//                                   plus anciens. Avec « -etm », le sceau porte sur le
//                                   texte chiffré, ce qui est plus sûr ; sans, sur le
//                                   texte clair.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <bearssl.h>
#include <denyx/system.h>
#include <denyx/version.h>
#include "ssh.h"

#define CLIENT_VERSION "SSH-2.0-denyx_" DENYX_VERSION
#define INPUT_SIZE (PACKET_MAX + 4096)
// Après tant d'octets avec les mêmes clés, on en change : c'est la prudence d'usage.
// (Les essais le compilent avec une valeur bien plus petite, pour le voir arriver.)
#ifndef REKEY_BYTES
#define REKEY_BYTES (1ull << 30)
#endif

// Nos listes, dans l'ordre de préférence
#define KEX_NAMES "curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256"
#define CIPHER_NAMES "chacha20-poly1305@openssh.com,aes256-ctr,aes192-ctr,aes128-ctr"
#define MAC_NAMES "hmac-sha2-256-etm@openssh.com,hmac-sha2-512-etm@openssh.com," \
                  "hmac-sha2-256,hmac-sha2-512"
// Une parade à l'attaque « Terrapin » (2023), où quelqu'un sur le chemin supprimait des
// paquets pendant l'échange des clés sans que cela se voie. Si les deux côtés
// l'annoncent : aucun message superflu avant les clés, et les numéros de paquets
// repartent de zéro quand elles changent.
#define STRICT_CLIENT "kex-strict-c-v00@openssh.com"
#define STRICT_SERVER "kex-strict-s-v00@openssh.com"

enum { CIPHER_CHACHA = 1, CIPHER_AES };
struct cipher {
    const char *name;
    int kind;
    size_t key_size, block_size;
};
static const struct cipher ciphers[] = {
    { "chacha20-poly1305@openssh.com", CIPHER_CHACHA, 64, 8 },
    { "aes256-ctr", CIPHER_AES, 32, 16 },
    { "aes192-ctr", CIPHER_AES, 24, 16 },
    { "aes128-ctr", CIPHER_AES, 16, 16 },
};
struct mac {
    const char *name;
    const br_hash_class *hash;
    size_t size;
    int encrypt_then_mac;           // le sceau porte sur le texte chiffré
};
static const struct mac macs[] = {
    { "hmac-sha2-256-etm@openssh.com", &br_sha256_vtable, 32, 1 },
    { "hmac-sha2-512-etm@openssh.com", &br_sha512_vtable, 64, 1 },
    { "hmac-sha2-256", &br_sha256_vtable, 32, 0 },
    { "hmac-sha2-512", &br_sha512_vtable, 64, 0 },
};

// Un sens de la conversation : ce qu'on envoie, ou ce qu'on reçoit
struct direction {
    const struct cipher *cipher;    // 0 : encore en clair
    const struct mac *mac;          // 0 avec ChaCha20, qui a son propre sceau
    uint8_t key[64];                // ChaCha20 : la clé des données, puis celle des longueurs
    br_aes_gen_ctrcbc_keys aes;
    uint8_t counter[16];            // AES-CTR : le compteur, qui avance à chaque bloc
    br_hmac_key_context mac_key;
    uint32_t sequence;              // le numéro du prochain paquet
    uint64_t bytes;                 // passés avec ces clés
};

static int connection = -1;
static const char *host;
static int port;
static char server_version[256];
static struct direction sending, receiving;
static uint8_t *input, *output;
static size_t input_start, input_end;       // ce qui est reçu et pas encore lu

static uint8_t session_id[32];              // le H du premier échange
static int have_session;                    // le premier échange est fait
static int strict;                          // voir STRICT_CLIENT
static char host_key_algorithm[64];
static uint8_t *host_key;                   // la clé du serveur, qui ne doit plus changer
static size_t host_key_length;

static br_chacha20_run chacha;
static const br_block_ctrcbc_class *aes;

// Les messages de la session arrivés pendant un changement de clés qu'on a demandé
struct waiting {
    struct waiting *next;
    size_t length;
    uint8_t data[];
};
static struct waiting *first_waiting, *last_waiting, *delivered;

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

// ── Recevoir des octets ──
// Attend que `count` octets soient là, à partir de input_start
static void need(size_t count)
{
    if (input_start == input_end)
        input_start = input_end = 0;
    if (input_end - input_start >= count)
        return;
    if (input_start + count > INPUT_SIZE) {     // faire de la place au bout
        memmove(input, input + input_start, input_end - input_start);
        input_end -= input_start;
        input_start = 0;
    }
    while (input_end - input_start < count) {
        ssize_t n = read(connection, input + input_end, INPUT_SIZE - input_end);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            fatal("connection to %s lost: %s", host, strerror(errno));
        if (n == 0)
            fatal("connection closed by %s", host);
        input_end += (size_t)n;
    }
}

int transport_buffered(void)
{
    return input_end > input_start || first_waiting != 0;
}

// ── Les versions ──
// Le serveur a le droit d'envoyer d'autres lignes avant la sienne
static void exchange_versions(void)
{
    static const char mine[] = CLIENT_VERSION "\r\n";
    if (write_all(connection, mine, sizeof(mine) - 1) < 0)
        fatal("connection to %s lost: %s", host, strerror(errno));
    for (int lines = 0; lines < 64; lines++) {
        char line[sizeof(server_version)];
        size_t n = 0;
        for (;;) {
            need(1);
            char c = (char)input[input_start++];
            if (c == '\n')
                break;
            if (n + 1 >= sizeof(line))
                fatal("%s does not answer like an SSH server", host);
            line[n++] = c;
        }
        if (n && line[n - 1] == '\r')
            n--;
        line[n] = 0;
        if (strncmp(line, "SSH-", 4)) {
            debug("server says: %s", line);
            continue;
        }
        // 1.99 : un serveur qui parle les deux versions
        if (strncmp(line, "SSH-2.0-", 8) && strncmp(line, "SSH-1.99-", 9))
            fatal("%s speaks an old version of SSH (%s)", host, line);
        strcpy(server_version, line);
        debug("server version: %s", server_version);
        return;
    }
    fatal("%s does not answer like an SSH server", host);
}

// ── Chiffrer et sceller ──
// Le numéro du paquet sert de « nonce » à ChaCha20 : avec une même clé, il ne doit
// jamais servir deux fois. BearSSL veut 12 octets : les 8 que compte OpenSSH, précédés
// de 4 zéros (le haut du compteur de blocs, qui ne sert pas).
static void chacha_nonce(uint8_t nonce[12], uint32_t sequence)
{
    memset(nonce, 0, 8);
    put32(nonce + 8, sequence);
}

static void aes_ctr(struct direction *d, uint8_t *data, size_t length)
{
    aes->ctr(&d->aes.vtable, d->counter, data, length);
}

// HMAC du numéro du paquet suivi de ces octets
static void seal(const struct direction *d, const uint8_t *data, size_t length, uint8_t *out)
{
    br_hmac_context hmac;
    uint8_t sequence[4];
    put32(sequence, d->sequence);
    br_hmac_init(&hmac, &d->mac_key, 0);
    br_hmac_update(&hmac, sequence, sizeof(sequence));
    br_hmac_update(&hmac, data, length);
    br_hmac_out(&hmac, out);
}

static void send_message(const uint8_t *message, size_t length)
{
    struct direction *d = &sending;
    if (length > PACKET_MAX - 64)
        fatal("message too long to send");
    int is_chacha = d->cipher && d->cipher->kind == CIPHER_CHACHA;
    int length_apart = is_chacha || (d->mac && d->mac->encrypt_then_mac);
    size_t block = d->cipher ? d->cipher->block_size : 8;
    // Le bourrage : au moins 4 octets, et ce qui est chiffré tombe sur un nombre entier
    // de blocs. La longueur en fait partie, sauf quand elle voyage à part.
    size_t counted = 1 + length + (length_apart ? 0 : 4);
    size_t padding = block - counted % block;
    if (padding < 4)
        padding += block;
    size_t packet_length = 1 + length + padding, total = 4 + packet_length, seal_size = 0;
    uint8_t *p = output;
    put32(p, (uint32_t)packet_length);
    p[4] = (uint8_t)padding;
    memcpy(p + 5, message, length);
    random_bytes(p + 5 + length, padding);

    if (is_chacha) {
        uint8_t nonce[12], seal_key[32] = { 0 };
        chacha_nonce(nonce, d->sequence);
        chacha(d->key + 32, nonce, 0, p, 4);            // la longueur, avec sa propre clé
        chacha(d->key, nonce, 0, seal_key, sizeof(seal_key));   // la clé du sceau : le bloc 0
        chacha(d->key, nonce, 1, p + 4, packet_length);
        poly1305(p + total, p, total, seal_key);
        seal_size = 16;
    } else if (d->cipher) {
        seal_size = d->mac->size;
        if (d->mac->encrypt_then_mac) {
            aes_ctr(d, p + 4, packet_length);
            seal(d, p, total, p + total);
        } else {
            seal(d, p, total, p + total);
            aes_ctr(d, p, total);
        }
    }
    if (write_all(connection, p, total + seal_size) < 0)
        fatal("connection to %s lost: %s", host, strerror(errno));
    d->sequence++;
    d->bytes += total;
}

void packet_send(const struct buffer *message)
{
    send_message(message->data, message->length);
}

static void check_length(size_t packet_length, int aligned)
{
    // Une longueur absurde : le paquet est abîmé, ou les clés ne sont pas les mêmes
    if (packet_length < 6 || packet_length > PACKET_MAX || !aligned)
        fatal("%s sent a damaged packet (bad length)", host);
}

// Le prochain paquet, quel qu'il soit : renvoie le type du message
static int receive_message(struct reader *r)
{
    struct direction *d = &receiving;
    size_t packet_length, seal_size = 0;
    uint8_t *p, found[64];
    if (!d->cipher) {
        need(4);
        packet_length = get32(input + input_start);
        check_length(packet_length, (packet_length + 4) % 8 == 0);
        need(4 + packet_length);
        p = input + input_start;
    } else if (d->cipher->kind == CIPHER_CHACHA) {
        uint8_t nonce[12], seal_key[32] = { 0 }, length_bytes[4];
        seal_size = 16;
        chacha_nonce(nonce, d->sequence);
        need(4);
        memcpy(length_bytes, input + input_start, 4);
        chacha(d->key + 32, nonce, 0, length_bytes, 4);
        packet_length = get32(length_bytes);
        check_length(packet_length, packet_length % 8 == 0);
        need(4 + packet_length + seal_size);
        p = input + input_start;
        // Le sceau d'abord : on ne déchiffre rien qui n'ait été vérifié
        chacha(d->key, nonce, 0, seal_key, sizeof(seal_key));
        poly1305(found, p, 4 + packet_length, seal_key);
        if (!same_bytes(found, p + 4 + packet_length, seal_size))
            fatal("%s sent a damaged packet (bad seal)", host);
        chacha(d->key, nonce, 1, p + 4, packet_length);
    } else if (d->mac->encrypt_then_mac) {
        seal_size = d->mac->size;
        need(4);
        packet_length = get32(input + input_start);
        check_length(packet_length, packet_length % 16 == 0);
        need(4 + packet_length + seal_size);
        p = input + input_start;
        seal(d, p, 4 + packet_length, found);
        if (!same_bytes(found, p + 4 + packet_length, seal_size))
            fatal("%s sent a damaged packet (bad seal)", host);
        aes_ctr(d, p + 4, packet_length);
    } else {
        // La longueur est chiffrée avec le reste : déchiffrer le premier bloc pour la lire
        seal_size = d->mac->size;
        need(16);
        aes_ctr(d, input + input_start, 16);
        packet_length = get32(input + input_start);
        check_length(packet_length, (packet_length + 4) % 16 == 0);
        need(4 + packet_length + seal_size);
        p = input + input_start;
        aes_ctr(d, p + 16, packet_length + 4 - 16);
        seal(d, p, 4 + packet_length, found);
        if (!same_bytes(found, p + 4 + packet_length, seal_size))
            fatal("%s sent a damaged packet (bad seal)", host);
    }
    size_t padding = p[4];
    if (padding < 4 || padding + 2 > packet_length)
        fatal("%s sent a damaged packet (bad padding)", host);
    *r = (struct reader){ p + 5, packet_length - 1 - padding, 0, 0 };
    input_start += 4 + packet_length + seal_size;
    d->sequence++;
    d->bytes += 4 + packet_length;
    return get_byte(r);
}

// Le serveur raccroche, et dit pourquoi
__attribute__((noreturn)) static void report_disconnect(struct reader *r)
{
    char reason[200];
    get_number(r);
    get_text(r, reason, sizeof(reason));
    for (char *c = reason; *c; c++)             // pas de séquences d'échappement à l'écran
        if ((unsigned char)*c < ' ' || *c == 127)
            *c = ' ';
    fatal("%s closed the connection%s%s", host, reason[0] ? ": " : "", reason);
}

// ── L'échange des clés ──
static int name_in_list(const uint8_t *list, size_t list_length, const char *name, size_t length)
{
    for (size_t start = 0; start <= list_length;) {
        size_t end = start;
        while (end < list_length && list[end] != ',')
            end++;
        if (end - start == length && !memcmp(list + start, name, length))
            return 1;
        start = end + 1;
    }
    return 0;
}

// Le premier nom de notre liste que le serveur connaît aussi
static int choose(const char *ours, const uint8_t *theirs, size_t theirs_length, char *chosen,
                  size_t size)
{
    for (const char *name = ours; *name;) {
        size_t length = strcspn(name, ",");
        if (length < size && name_in_list(theirs, theirs_length, name, length)) {
            memcpy(chosen, name, length);
            chosen[length] = 0;
            return 1;
        }
        name += length + (name[length] == ',');
    }
    return 0;
}

// Le serveur a-t-il mis ce nom en tête de sa liste ?
static int is_first(const uint8_t *list, size_t list_length, const char *name)
{
    size_t length = strlen(name);
    return list_length >= length && !memcmp(list, name, length)
        && (list_length == length || list[length] == ',');
}

__attribute__((noreturn)) static void no_agreement(const char *what, const uint8_t *theirs,
                                                   size_t length)
{
    char offered[400];
    snprintf(offered, sizeof(offered), "%.*s", (int)length, (const char *)theirs);
    for (char *c = offered; *c; c++)
        if ((unsigned char)*c < ' ' || *c == 127)
            *c = ' ';
    fatal("no %s in common with %s, which offers: %s", what, host, offered);
}

// Attend ce message-là. Pendant le premier échange en mode strict, rien d'autre n'est
// permis ; sinon le serveur peut glisser des messages sans effet.
static void receive_expected(struct reader *r, int expected, int nothing_else)
{
    for (;;) {
        int type = receive_message(r);
        if (type == expected)
            return;
        if (type == MSG_DISCONNECT)
            report_disconnect(r);
        if (nothing_else || (type != MSG_IGNORE && type != MSG_DEBUG && type != MSG_UNIMPLEMENTED))
            fatal("%s sent an unexpected message (%d) during the key exchange", host, type);
    }
}

// Les clés sortent toutes de K et de H, par SHA-256, avec une lettre différente pour
// chaque usage : K1 = HASH(K, H, lettre, session), puis K2 = HASH(K, H, K1) s'il en faut
// plus long.
static void derive(uint8_t *out, size_t size, char letter, const struct buffer *k,
                   const uint8_t h[32])
{
    br_sha256_context hash;
    uint8_t block[32];
    br_sha256_init(&hash);
    br_sha256_update(&hash, k->data, k->length);
    br_sha256_update(&hash, h, 32);
    br_sha256_update(&hash, &letter, 1);
    br_sha256_update(&hash, session_id, sizeof(session_id));
    br_sha256_out(&hash, block);
    for (size_t have = 0;;) {
        size_t n = size - have < sizeof(block) ? size - have : sizeof(block);
        memcpy(out + have, block, n);
        have += n;
        if (have == size)
            break;
        br_sha256_init(&hash);
        br_sha256_update(&hash, k->data, k->length);
        br_sha256_update(&hash, h, 32);
        br_sha256_update(&hash, out, have);
        br_sha256_out(&hash, block);
    }
    wipe(block, sizeof(block));
}

// Prépare un sens avec ses nouvelles clés. letters : celles du compteur, de la clé et
// du sceau, qui ne sont pas les mêmes dans les deux sens.
static void prepare(struct direction *d, const char *cipher_name, const char *mac_name,
                    const char *letters, const struct buffer *k, const uint8_t h[32])
{
    memset(d, 0, sizeof(*d));
    for (size_t i = 0; i < sizeof(ciphers) / sizeof(ciphers[0]); i++)
        if (!strcmp(ciphers[i].name, cipher_name))
            d->cipher = &ciphers[i];
    derive(d->key, d->cipher->key_size, letters[1], k, h);
    if (d->cipher->kind != CIPHER_AES)
        return;
    uint8_t mac_key[64];
    for (size_t i = 0; i < sizeof(macs) / sizeof(macs[0]); i++)
        if (!strcmp(macs[i].name, mac_name))
            d->mac = &macs[i];
    derive(d->counter, sizeof(d->counter), letters[0], k, h);
    derive(mac_key, d->mac->size, letters[2], k, h);
    aes->init(&d->aes.vtable, d->key, d->cipher->key_size);
    br_hmac_key_init(&d->mac_key, d->mac->hash, mac_key, d->mac->size);
    wipe(mac_key, sizeof(mac_key));
}

static void keep_for_later(const struct reader *r)
{
    struct waiting *w = malloc(sizeof(*w) + r->length);
    if (!w)
        fatal("out of memory");
    w->next = 0;
    w->length = r->length;
    memcpy(w->data, r->data, r->length);
    if (last_waiting)
        last_waiting->next = w;
    else
        first_waiting = w;
    last_waiting = w;
}

// Un échange complet. their_kexinit : la liste du serveur si c'est lui qui a commencé
// (elle est recopiée), 0 si c'est nous.
static void exchange_keys(const uint8_t *their_kexinit, size_t their_length)
{
    int initial = !have_session, other_first = 0;
    struct buffer mine = { 0 }, message = { 0 }, summary = { 0 }, k = { 0 };
    struct reader r;
    uint8_t *theirs = 0;
    if (their_kexinit) {
        if (!(theirs = malloc(their_length)))
            fatal("out of memory");
        memcpy(theirs, their_kexinit, their_length);
    }

    // Notre liste. Après le premier échange, la clé du serveur ne doit plus changer :
    // on redemande le même algorithme.
    char host_key_names[256], cookie[16];
    if (initial)
        known_hosts_order(host, port, host_key_names, sizeof(host_key_names));
    else
        strcpy(host_key_names, host_key_algorithm);
    random_bytes(cookie, sizeof(cookie));
    buffer_start(&mine, MSG_KEXINIT);
    put_bytes(&mine, cookie, sizeof(cookie));
    put_text(&mine, initial ? KEX_NAMES "," STRICT_CLIENT : KEX_NAMES);
    put_text(&mine, host_key_names);
    put_text(&mine, CIPHER_NAMES);      // ce qu'on envoie
    put_text(&mine, CIPHER_NAMES);      // ce qu'on reçoit
    put_text(&mine, MAC_NAMES);
    put_text(&mine, MAC_NAMES);
    put_text(&mine, "none");            // pas de compression
    put_text(&mine, "none");
    put_text(&mine, "");                // ni de langue préférée
    put_text(&mine, "");
    put_byte(&mine, 0);                 // on n'envoie pas la suite d'avance
    put_number(&mine, 0);
    packet_send(&mine);

    // Celle du serveur
    while (!theirs) {
        int type = receive_message(&r);
        if (type == MSG_KEXINIT) {
            their_length = r.length;
            if (!(theirs = malloc(their_length)))
                fatal("out of memory");
            memcpy(theirs, r.data, their_length);
        } else if (type == MSG_DISCONNECT)
            report_disconnect(&r);
        else if (type == MSG_IGNORE || type == MSG_DEBUG || type == MSG_UNIMPLEMENTED)
            other_first = 1;
        else if (initial)
            fatal("%s sent an unexpected message (%d) before the key exchange", host, type);
        else
            keep_for_later(&r);         // la session continue pendant ce temps
    }
    struct reader lists = { theirs, their_length, 17, 0 };     // après le type et 16 octets au hasard
    const uint8_t *list[10];
    size_t length[10];
    for (int i = 0; i < 10; i++)
        list[i] = get_string(&lists, &length[i]);
    int guess_follows = get_byte(&lists);
    get_number(&lists);
    if (lists.failed)
        fatal("%s sent a damaged key exchange proposal", host);

    char kex[64], cipher_out[64], cipher_in[64], mac_out[64] = "", mac_in[64] = "", none[8];
    if (!choose(KEX_NAMES, list[0], length[0], kex, sizeof(kex)))
        no_agreement("key exchange method", list[0], length[0]);
    if (!choose(host_key_names, list[1], length[1], host_key_algorithm, sizeof(host_key_algorithm)))
        no_agreement("host key type", list[1], length[1]);
    if (!choose(CIPHER_NAMES, list[2], length[2], cipher_out, sizeof(cipher_out)))
        no_agreement("cipher", list[2], length[2]);
    if (!choose(CIPHER_NAMES, list[3], length[3], cipher_in, sizeof(cipher_in)))
        no_agreement("cipher", list[3], length[3]);
    if (strncmp(cipher_out, "chacha", 6)
        && !choose(MAC_NAMES, list[4], length[4], mac_out, sizeof(mac_out)))
        no_agreement("integrity check", list[4], length[4]);
    if (strncmp(cipher_in, "chacha", 6)
        && !choose(MAC_NAMES, list[5], length[5], mac_in, sizeof(mac_in)))
        no_agreement("integrity check", list[5], length[5]);
    if (!choose("none", list[6], length[6], none, sizeof(none))
        || !choose("none", list[7], length[7], none, sizeof(none)))
        fatal("%s insists on compression, which is not supported", host);
    if (initial) {
        strict = name_in_list(list[0], length[0], STRICT_SERVER, strlen(STRICT_SERVER));
        if (strict && other_first)
            fatal("%s sent an unexpected message before the key exchange", host);
    }
    debug("key exchange: %s, host key: %s%s", kex, host_key_algorithm, strict ? ", strict" : "");
    debug("cipher: %s %s (sent), %s %s (received)", cipher_out, mac_out, cipher_in, mac_in);

    // Notre secret et son image. Le secret est tiré au hasard à chaque échange et ne
    // sort jamais d'ici : même si la clé du serveur était volée plus tard, les
    // conversations d'aujourd'hui resteraient illisibles.
    int curve = !strcmp(kex, "ecdh-sha2-nistp256") ? BR_EC_secp256r1 : BR_EC_curve25519;
    const br_ec_impl *ec = br_ec_get_default();
    uint8_t secret_bytes[BR_EC_KBUF_PRIV_MAX_SIZE], public_bytes[BR_EC_KBUF_PUB_MAX_SIZE];
    uint8_t shared[BR_EC_KBUF_PUB_MAX_SIZE];
    br_ec_private_key secret;
    br_ec_public_key public;
    if (!br_ec_keygen(random_generator(), ec, &secret, secret_bytes, curve)
        || !br_ec_compute_pub(ec, &public, public_bytes, &secret))
        fatal("cannot make a key for the exchange");
    buffer_start(&message, MSG_KEX_ECDH_INIT);
    put_string(&message, public.q, public.qlen);
    packet_send(&message);

    // Le serveur avait le droit d'envoyer sa réponse d'avance, en pariant sur les
    // algorithmes : si le pari est perdu, cette réponse est à jeter
    if (guess_follows && (!is_first(list[0], length[0], kex)
                          || !is_first(list[1], length[1], host_key_algorithm)))
        receive_message(&r);
    receive_expected(&r, MSG_KEX_ECDH_REPLY, initial && strict);
    size_t blob_length, image_length, signature_length;
    const uint8_t *blob = get_string(&r, &blob_length);
    const uint8_t *image = get_string(&r, &image_length);
    const uint8_t *signature = get_string(&r, &signature_length);
    if (r.failed || image_length != public.qlen)
        fatal("%s sent a damaged key exchange reply", host);

    // K : notre secret appliqué à l'image du serveur. BearSSL refuse une image qui n'est
    // pas sur la courbe ; avec Curve25519 il faut en plus refuser un résultat nul, par
    // lequel un tricheur imposerait un K connu d'avance.
    memcpy(shared, image, image_length);
    if (!ec->mul(shared, image_length, secret.x, secret.xlen, curve))
        fatal("%s sent an invalid key exchange value", host);
    const uint8_t *coordinate = curve == BR_EC_curve25519 ? shared : shared + 1;
    uint8_t any = 0;
    for (int i = 0; i < 32; i++)
        any |= coordinate[i];
    if (!any)
        fatal("%s sent an invalid key exchange value", host);
    buffer_start(&k, -1);
    put_big_number(&k, coordinate, 32);

    // H : le résumé de tout l'échange. Si quelqu'un avait changé un seul octet des
    // listes ou des images, le serveur et nous n'aurions pas le même H, et sa signature
    // ne passerait pas.
    uint8_t h[32];
    br_sha256_context hash;
    buffer_start(&summary, -1);
    put_text(&summary, CLIENT_VERSION);
    put_text(&summary, server_version);
    put_string(&summary, mine.data, mine.length);
    put_string(&summary, theirs, their_length);
    put_string(&summary, blob, blob_length);
    put_string(&summary, public.q, public.qlen);
    put_string(&summary, image, image_length);
    put_bytes(&summary, k.data, k.length);
    br_sha256_init(&hash);
    br_sha256_update(&hash, summary.data, summary.length);
    br_sha256_out(&hash, h);

    if (!hostkey_verify(host_key_algorithm, blob, blob_length, signature, signature_length, h,
                        sizeof(h)))
        fatal("%s could not prove its identity: bad signature", host);
    if (initial) {
        known_hosts_check(host, port, blob, blob_length);
        if (!(host_key = malloc(blob_length)))
            fatal("out of memory");
        memcpy(host_key, blob, blob_length);
        host_key_length = blob_length;
        memcpy(session_id, h, sizeof(h));
        have_session = 1;
    } else if (blob_length != host_key_length || memcmp(blob, host_key, blob_length))
        fatal("%s changed its key during the session", host);

    // Les nouvelles clés. Chaque côté les prend en service juste après son NEWKEYS.
    struct direction next;
    buffer_start(&message, MSG_NEWKEYS);
    packet_send(&message);
    prepare(&next, cipher_out, mac_out, "ACE", &k, h);
    next.sequence = strict ? 0 : sending.sequence;
    sending = next;
    receive_expected(&r, MSG_NEWKEYS, initial && strict);
    prepare(&next, cipher_in, mac_in, "BDF", &k, h);
    next.sequence = strict ? 0 : receiving.sequence;
    receiving = next;

    wipe(&next, sizeof(next));
    wipe(secret_bytes, sizeof(secret_bytes));
    wipe(shared, sizeof(shared));
    wipe(h, sizeof(h));
    buffer_free(&k);
    buffer_free(&summary);
    buffer_free(&message);
    buffer_free(&mine);
    free(theirs);
}

// ── Pour les étages du dessus ──
int packet_receive(struct reader *r)
{
    free(delivered);
    delivered = 0;
    for (;;) {
        if (first_waiting) {
            delivered = first_waiting;
            first_waiting = delivered->next;
            if (!first_waiting)
                last_waiting = 0;
            *r = (struct reader){ delivered->data, delivered->length, 0, 0 };
            return get_byte(r);
        }
        if (sending.bytes > REKEY_BYTES || receiving.bytes > REKEY_BYTES) {
            debug("changing keys");
            exchange_keys(0, 0);
            continue;
        }
        int type = receive_message(r);
        switch (type) {
        case MSG_DISCONNECT:
            report_disconnect(r);
        case MSG_IGNORE: case MSG_UNIMPLEMENTED: case MSG_EXT_INFO:
            break;
        case MSG_DEBUG:
            if (verbose) {
                char text[200];
                get_byte(r);
                get_text(r, text, sizeof(text));
                fprintf(stderr, "ssh: server debug: ");
                show_text(2, text, strlen(text));
                fprintf(stderr, "\n");
            }
            break;
        case MSG_KEXINIT:               // le serveur veut changer de clés
            debug("changing keys, at the server's request");
            exchange_keys(r->data, r->length);
            break;
        default:
            return type;
        }
    }
}

void transport_start(int fd, const char *host_name, int host_port)
{
    connection = fd;
    host = host_name;
    port = host_port;
    input = malloc(INPUT_SIZE);
    output = malloc(PACKET_MAX + 64);
    if (!input || !output)
        fatal("out of memory");
    // Les versions les plus rapides que ce processeur permet, sinon celles en C pur
    chacha = br_chacha20_sse2_get();
    if (!chacha)
        chacha = br_chacha20_ct_run;
    aes = br_aes_x86ni_ctrcbc_get_vtable();
    if (!aes)
        aes = &br_aes_ct64_ctrcbc_vtable;
    exchange_versions();
    exchange_keys(0, 0);
}

void transport_stop(const char *reason)
{
    struct buffer message = { 0 };
    buffer_start(&message, MSG_DISCONNECT);
    put_number(&message, DISCONNECT_BY_APPLICATION);
    put_text(&message, reason);
    put_text(&message, "");
    packet_send(&message);
    buffer_free(&message);
}
