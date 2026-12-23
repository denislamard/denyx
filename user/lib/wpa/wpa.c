// WPA2 à mot de passe : voir wpa.h.
//
// L'échange, vu de l'appareil (norme IEEE 802.11, « 4-way handshake ») :
//
//   1. la box envoie un nombre aléatoire, ANonce ;
//   2. on tire le nôtre, SNonce. Avec le mot de passe et les deux adresses, les deux
//      côtés peuvent maintenant calculer les mêmes clés (wpa_keys) sans que le mot
//      de passe ait circulé. On envoie SNonce, signé avec la clé kck ;
//   3. la box a vérifié notre signature : on a donc le bon mot de passe. Elle
//      envoie, signée elle aussi et chiffrée avec kek, la clé de groupe ;
//   4. on vérifie sa signature : c'est donc la vraie box. On accuse réception, et
//      on donne les clés à la carte, qui chiffre tout ensuite.
//
// Plus tard, la box change parfois la clé de groupe : deux messages de plus, sur le
// même modèle.
#include "wpa.h"

#include <bearssl.h>
#include <string.h>

// ── Le format d'un message EAPOL-Key ──
// Tous les nombres sont écrits l'octet fort d'abord
#define EAPOL_TYPE_KEY      3
#define AT_VERSION          0           // en-tête 802.1X : version, type, taille de la suite
#define AT_TYPE             1
#define AT_LENGTH           2
#define AT_DESCRIPTOR       4           // 2 : RSN (WPA2)
#define AT_INFO             5           // les bits KEY_...
#define AT_KEY_LENGTH       7
#define AT_REPLAY           9           // compteur : un message déjà vu est refusé
#define AT_NONCE            17
#define AT_COUNTER          65          // numéro de trame de la clé de groupe
#define AT_MIC              81          // la signature
#define AT_DATA_LENGTH      97
#define AT_DATA             99
#define MIC_SIZE            16

#define KEY_VERSION         0x0007      // 2 : signature HMAC-SHA1, chiffrement AES
#define KEY_PAIRWISE        0x0008      // la clé de l'appareil, pas celle du groupe
#define KEY_INSTALL         0x0040
#define KEY_ACK             0x0080      // la box attend une réponse
#define KEY_MIC             0x0100      // le message est signé
#define KEY_SECURE          0x0200
#define KEY_ERROR           0x0400
#define KEY_REQUEST         0x0800
#define KEY_ENCRYPTED       0x1000      // les données sont chiffrées avec kek

const uint8_t wpa_rsn[WPA_RSN_SIZE] = {
    48, 20,                             // l'élément RSN, 20 octets
    1, 0,                               // version 1
    0x00, 0x0F, 0xAC, 4,                // les trames du groupe : CCMP
    1, 0, 0x00, 0x0F, 0xAC, 4,          // les nôtres : CCMP
    1, 0, 0x00, 0x0F, 0xAC, 2,          // on prouve qui on est par un mot de passe
    0, 0,                               // rien de plus
};

static unsigned get16(const uint8_t *m)
{
    return (unsigned)m[0] << 8 | m[1];
}

static void put16(uint8_t *m, unsigned v)
{
    m[0] = (uint8_t)(v >> 8);
    m[1] = (uint8_t)v;
}

// ── Les calculs ──
// HMAC-SHA1 de plusieurs morceaux mis bout à bout
struct part {
    const void *data;
    size_t size;
};

static void hmac_sha1(const uint8_t *key, size_t key_size, const struct part *parts, int count,
                      uint8_t out[20])
{
    br_hmac_key_context k;
    br_hmac_context h;
    br_hmac_key_init(&k, &br_sha1_vtable, key, key_size);
    br_hmac_init(&h, &k, 0);
    for (int i = 0; i < count; i++)
        br_hmac_update(&h, parts[i].data, parts[i].size);
    br_hmac_out(&h, out);
}

// PBKDF2 : SHA-1 répété 4096 fois par bloc de 20 octets, pour qu'essayer tous les
// mots de passe du dictionnaire coûte cher
void wpa_psk(const char *passphrase, const uint8_t *ssid, size_t ssid_size,
             uint8_t psk[WPA_PSK_SIZE])
{
    br_hmac_key_context k;
    br_hmac_key_init(&k, &br_sha1_vtable, passphrase, strlen(passphrase));
    for (unsigned block = 1; block <= 2; block++) {
        uint8_t u[20], t[20], index[4] = { 0, 0, 0, (uint8_t)block };
        br_hmac_context h;
        br_hmac_init(&h, &k, 0);
        br_hmac_update(&h, ssid, ssid_size);
        br_hmac_update(&h, index, sizeof(index));
        br_hmac_out(&h, u);
        memcpy(t, u, sizeof(t));
        for (int i = 1; i < 4096; i++) {
            br_hmac_init(&h, &k, 0);
            br_hmac_update(&h, u, sizeof(u));
            br_hmac_out(&h, u);
            for (unsigned j = 0; j < sizeof(t); j++)
                t[j] ^= u[j];
        }
        memcpy(psk + (block - 1) * 20, t, block == 1 ? 20 : WPA_PSK_SIZE - 20);
    }
}

// La fonction « PRF » de la norme : autant d'octets qu'on veut à partir d'une clé,
// d'un nom et de données
static void prf(const uint8_t *key, size_t key_size, const char *label, const uint8_t *data,
                size_t data_size, uint8_t *out, size_t out_size)
{
    uint8_t zero = 0, round = 0, block[20];
    struct part parts[4] = {
        { label, strlen(label) }, { &zero, 1 }, { data, data_size }, { &round, 1 },
    };
    for (size_t done = 0; done < out_size; round++) {
        hmac_sha1(key, key_size, parts, 4, block);
        size_t n = out_size - done < sizeof(block) ? out_size - done : sizeof(block);
        memcpy(out + done, block, n);
        done += n;
    }
}

// Les clés de l'échange : le mot de passe, les deux adresses et les deux nombres
// aléatoires, les plus petits d'abord pour que la box et nous écrivions la même chose
static void derive_keys(struct wpa_session *s)
{
    uint8_t data[2 * 6 + 2 * WPA_NONCE_SIZE], out[48];
    int ap_first = memcmp(s->ap, s->station, 6) < 0;
    memcpy(data, ap_first ? s->ap : s->station, 6);
    memcpy(data + 6, ap_first ? s->station : s->ap, 6);
    int anonce_first = memcmp(s->anonce, s->snonce, WPA_NONCE_SIZE) < 0;
    memcpy(data + 12, anonce_first ? s->anonce : s->snonce, WPA_NONCE_SIZE);
    memcpy(data + 12 + WPA_NONCE_SIZE, anonce_first ? s->snonce : s->anonce, WPA_NONCE_SIZE);
    prf(s->psk, WPA_PSK_SIZE, "Pairwise key expansion", data, sizeof(data), out, sizeof(out));
    memcpy(s->keys.kck, out, 16);
    memcpy(s->keys.kek, out + 16, 16);
    memcpy(s->keys.tk, out + 32, 16);
    s->have_keys = 1;
}

// La signature d'un message : HMAC-SHA1 du message entier, la place de la signature
// à zéro, dont on garde 16 octets
static void sign(const struct wpa_keys *keys, const uint8_t *frame, size_t size,
                 uint8_t mic[MIC_SIZE])
{
    static const uint8_t zero[MIC_SIZE];
    uint8_t whole[20];
    struct part parts[3] = {
        { frame, AT_MIC }, { zero, MIC_SIZE }, { frame + AT_MIC + MIC_SIZE, size - AT_MIC - MIC_SIZE },
    };
    hmac_sha1(keys->kck, sizeof(keys->kck), parts, 3, whole);
    memcpy(mic, whole, MIC_SIZE);
}

// Compare sans s'arrêter à la première différence : le temps passé ne dit rien
static int same(const uint8_t *a, const uint8_t *b, size_t size)
{
    uint8_t different = 0;
    for (size_t i = 0; i < size; i++)
        different |= a[i] ^ b[i];
    return !different;
}

// Déchiffre une clé emballée par AES (RFC 3394). `size` est la taille emballée,
// multiple de 8 ; le résultat en fait 8 de moins. Renvoie 0 si kek n'est pas la
// bonne clé ou si les données ont été modifiées.
static int unwrap(const uint8_t kek[16], const uint8_t *in, size_t size, uint8_t *out)
{
    if (size < 24 || size % 8)
        return 0;
    size_t n = size / 8 - 1;
    uint8_t a[8], block[16], iv[16];
    br_aes_ct_cbcdec_keys aes;
    br_aes_ct_cbcdec_init(&aes, kek, 16);
    memcpy(a, in, 8);
    memcpy(out, in + 8, n * 8);
    for (int j = 5; j >= 0; j--) {
        for (size_t i = n; i >= 1; i--) {
            uint64_t t = n * (unsigned)j + i;
            memcpy(block, a, 8);
            for (int k = 0; k < 8; k++)
                block[7 - k] ^= (uint8_t)(t >> (8 * k));
            memcpy(block + 8, out + (i - 1) * 8, 8);
            memset(iv, 0, sizeof(iv));  // un seul bloc, sans chaînage
            br_aes_ct_cbcdec_run(&aes, iv, block, sizeof(block));
            memcpy(a, block, 8);
            memcpy(out + (i - 1) * 8, block + 8, 8);
        }
    }
    static const uint8_t expected[8] = { 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6 };
    return same(a, expected, 8);
}

// ── Les messages ──
// Prépare une réponse : l'en-tête, les bits `info`, le compteur du message auquel
// on répond, et `data_size` octets de données. Renvoie sa taille.
static size_t prepare_reply(uint8_t *reply, const uint8_t *frame, unsigned info,
                            const uint8_t *nonce, const uint8_t *data, size_t data_size)
{
    size_t size = AT_DATA + data_size;
    memset(reply, 0, size);
    reply[AT_VERSION] = frame[AT_VERSION];
    reply[AT_TYPE] = EAPOL_TYPE_KEY;
    put16(reply + AT_LENGTH, (unsigned)(size - 4));
    reply[AT_DESCRIPTOR] = frame[AT_DESCRIPTOR];
    put16(reply + AT_INFO, info);
    memcpy(reply + AT_REPLAY, frame + AT_REPLAY, 8);
    if (nonce)
        memcpy(reply + AT_NONCE, nonce, WPA_NONCE_SIZE);
    put16(reply + AT_DATA_LENGTH, (unsigned)data_size);
    if (data_size)
        memcpy(reply + AT_DATA, data, data_size);
    return size;
}

// Cherche la clé de groupe dans les données déchiffrées : une suite d'éléments
// « type, taille, contenu ». Vérifie au passage l'élément RSN de la box. Renvoie 0
// si quelque chose ne va pas (s->why le dit).
static int read_key_data(struct wpa_session *s, const uint8_t *data, size_t size,
                         uint8_t *gtk, size_t *gtk_size, int *gtk_index)
{
    *gtk_size = 0;
    for (size_t at = 0; at + 2 <= size;) {
        unsigned type = data[at], length = data[at + 1];
        if (type == 0xDD && !length)
            break;                      // le remplissage de la fin
        if (length > size - at - 2) {
            s->why = "key data cut short";
            return 0;
        }
        const uint8_t *body = data + at + 2;
        static const uint8_t group_key[4] = { 0x00, 0x0F, 0xAC, 1 };
        if (type == 0xDD && length >= 6 + 5 && !memcmp(body, group_key, 4)) {
            if (length - 6 > WPA_GTK_MAX) {
                s->why = "group key too long";
                return 0;
            }
            *gtk_index = body[4] & 3;
            *gtk_size = length - 6;
            memcpy(gtk, body + 6, *gtk_size);
        } else if (type == 48 && s->ap_rsn
                   && (length + 2 != s->ap_rsn_size || memcmp(data + at, s->ap_rsn, length + 2))) {
            s->why = "the access point changed what it announces";
            return 0;
        }
        at += 2 + length;
    }
    if (!*gtk_size)
        s->why = "no group key in the message";
    return *gtk_size != 0;
}

void wpa_start(struct wpa_session *s, const uint8_t psk[WPA_PSK_SIZE], const uint8_t ap[6],
               const uint8_t station[6], void (*random)(uint8_t *out, size_t size))
{
    memset(s, 0, sizeof(*s));
    memcpy(s->psk, psk, WPA_PSK_SIZE);
    memcpy(s->ap, ap, 6);
    memcpy(s->station, station, 6);
    s->random = random;
}

int wpa_receive(struct wpa_session *s, const uint8_t *frame, size_t size, uint8_t *reply,
                size_t *reply_size)
{
    *reply_size = 0;
    s->why = "not a key message";
    if (size < AT_DATA || frame[AT_TYPE] != EAPOL_TYPE_KEY || frame[AT_DESCRIPTOR] != 2)
        return WPA_NOTHING;
    size_t whole = 4 + get16(frame + AT_LENGTH), data_size = get16(frame + AT_DATA_LENGTH);
    s->why = "message cut short";
    if (whole > size || whole < AT_DATA || data_size > whole - AT_DATA)
        return WPA_NOTHING;
    unsigned info = get16(frame + AT_INFO);
    s->why = "kind of key not handled (only WPA2 with HMAC-SHA1 and AES)";
    if ((info & KEY_VERSION) != 2)
        return WPA_NOTHING;
    s->why = "not a message from an access point";
    if (!(info & KEY_ACK) || (info & (KEY_REQUEST | KEY_ERROR)))
        return WPA_NOTHING;

    // Le message 1 : le seul qui n'est pas signé
    if ((info & KEY_PAIRWISE) && !(info & KEY_MIC)) {
        s->why = "first message, but the keys are already in use";
        if (s->installed)
            return WPA_NOTHING;         // sinon n'importe qui pourrait relancer l'échange
        memcpy(s->anonce, frame + AT_NONCE, WPA_NONCE_SIZE);
        s->random(s->snonce, WPA_NONCE_SIZE);
        derive_keys(s);
        *reply_size = prepare_reply(reply, frame, 2 | KEY_PAIRWISE | KEY_MIC, s->snonce,
                                    wpa_rsn, WPA_RSN_SIZE);
        sign(&s->keys, reply, *reply_size, reply + AT_MIC);
        s->why = 0;
        return WPA_REPLY;
    }

    // Tous les autres sont signés avec kck, et leur compteur ne fait que monter
    s->why = "signed message before the first one";
    if (!s->have_keys || !(info & KEY_MIC))
        return WPA_NOTHING;
    uint8_t mic[MIC_SIZE];
    sign(&s->keys, frame, whole, mic);
    s->why = "wrong signature (wrong password?)";
    if (!same(mic, frame + AT_MIC, MIC_SIZE))
        return WPA_NOTHING;
    s->why = "message already seen";
    if (s->have_replay && memcmp(frame + AT_REPLAY, s->replay, 8) <= 0)
        return WPA_NOTHING;
    memcpy(s->replay, frame + AT_REPLAY, 8);
    s->have_replay = 1;

    // Les données : la clé de groupe, chiffrée avec kek
    static uint8_t data[WPA_FRAME_MAX];
    uint8_t gtk[WPA_GTK_MAX];
    size_t gtk_size = 0;
    int gtk_index = 0;
    s->why = "key data not encrypted, or too long";
    if (!(info & KEY_ENCRYPTED) || data_size > sizeof(data))
        return WPA_FAILED;
    s->why = "key data does not decrypt";
    if (!unwrap(s->keys.kek, frame + AT_DATA, data_size, data))
        return WPA_FAILED;
    if (!read_key_data(s, data, data_size - 8, gtk, &gtk_size, &gtk_index))
        return WPA_FAILED;
    int new_gtk = gtk_size != s->gtk_size || gtk_index != s->gtk_index
               || !same(gtk, s->gtk, gtk_size);
    if (new_gtk) {
        memcpy(s->gtk, gtk, gtk_size);
        s->gtk_size = gtk_size;
        s->gtk_index = gtk_index;
        memcpy(s->gtk_counter, frame + AT_COUNTER, 8);
    }
    s->why = 0;

    if (info & KEY_PAIRWISE) {          // le message 3
        if (!same(frame + AT_NONCE, s->anonce, WPA_NONCE_SIZE)) {
            s->why = "third message from another exchange";
            return WPA_NOTHING;
        }
        *reply_size = prepare_reply(reply, frame, 2 | KEY_PAIRWISE | KEY_MIC | KEY_SECURE, 0, 0, 0);
        sign(&s->keys, reply, *reply_size, reply + AT_MIC);
        // Si la box répète son message 3 parce que notre réponse s'est perdue, on
        // répond encore, mais on ne redonne pas la clé à la carte : ses numéros de
        // trame repartiraient de zéro, ce qui casse le chiffrement (attaque « KRACK »)
        if (s->installed)
            return WPA_REPLY;
        s->installed = 1;
        return WPA_CONNECTED;
    }
    // Une nouvelle clé de groupe
    if (!s->installed) {
        s->why = "group key before the end of the exchange";
        return WPA_NOTHING;
    }
    *reply_size = prepare_reply(reply, frame, 2 | KEY_MIC | KEY_SECURE, 0, 0, 0);
    sign(&s->keys, reply, *reply_size, reply + AT_MIC);
    return new_gtk ? WPA_NEW_GROUP_KEY : WPA_REPLY;
}
