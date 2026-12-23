// kernel/net/wifi_join.c : s'associer à une borne, les trames
//
// Avant d'échanger la moindre donnée, l'appareil se présente à la borne, en deux
// questions et deux réponses. Ce sont des trames 802.11 « de gestion », les mêmes
// pour toutes les cartes :
//
//   1. authentification : « je voudrais te parler » ; la borne répond oui ou non.
//      Avec WPA2, cette étape ne vérifie rien : c'est un reste du temps du WEP. Le
//      mot de passe est vérifié après, par l'échange des quatre messages
//      (user/lib/wpa) ;
//   2. association : « voici ce que je sais faire » (les débits, la protection
//      voulue) ; la borne répond par un numéro, qui est notre place chez elle.
//
// La borne peut aussi nous renvoyer plus tard (désauthentification).
//
// Ici, on ne fait que fabriquer et lire ces trames. Les émettre, régler le canal et
// dire au firmware à qui on parle, c'est le travail du pilote de la carte.
#include "net/wifi.h"

#define HEADER_SIZE         24
// Le premier octet d'une trame : son type (ici 0, gestion) et son sous-type
#define FRAME_ASSOC_REQUEST     0x00
#define FRAME_ASSOC_RESPONSE    0x10
#define FRAME_DISASSOCIATION    0xA0
#define FRAME_AUTHENTICATION    0xB0
#define FRAME_DEAUTHENTICATION  0xC0

#define CAPABILITY_ESS          0x0001  // on parle à une borne, pas d'appareil à appareil
#define CAPABILITY_PRIVACY      0x0010  // les données seront chiffrées
#define CAPABILITY_SHORT_PREAMBLE 0x0020
#define CAPABILITY_SHORT_SLOT   0x0400

#define ELEMENT_SSID            0
#define ELEMENT_RATES           1
#define ELEMENT_MORE_RATES      50

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)v;                  // dans une trame 802.11, l'octet faible d'abord
    p[1] = (uint8_t)(v >> 8);
}

static unsigned get16(const uint8_t *p)
{
    return (unsigned)(p[0] | p[1] << 8);
}

static int same_mac(const uint8_t *a, const uint8_t *b)
{
    for (int i = 0; i < 6; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

// L'en-tête d'une trame de gestion envoyée à la borne : pour qui, de qui, et de
// quel réseau (la borne elle-même). La durée et le numéro de séquence restent à
// zéro : la carte les remplit.
static uint32_t header(uint8_t *f, uint8_t kind, const uint8_t station[6], const uint8_t bssid[6])
{
    for (int i = 0; i < HEADER_SIZE; i++)
        f[i] = 0;
    f[0] = kind;
    for (int i = 0; i < 6; i++) {
        f[4 + i] = bssid[i];
        f[10 + i] = station[i];
        f[16 + i] = bssid[i];
    }
    return HEADER_SIZE;
}

uint32_t wifi_auth_request(uint8_t *f, const uint8_t station[6], const uint8_t bssid[6])
{
    uint32_t at = header(f, FRAME_AUTHENTICATION, station, bssid);
    put16(f + at, 0);                   // méthode 0 : « ouverte », sans secret
    put16(f + at + 2, 1);               // message 1 de l'échange ; la réponse porte le 2
    put16(f + at + 4, 0);
    return at + 6;
}

uint32_t wifi_assoc_request(uint8_t *f, const uint8_t station[6], const struct wifi_network *n,
                            const uint8_t *more, uint32_t more_size)
{
    // Les débits qu'on accepte, en demi-mégabits par seconde. Le bit du haut marque
    // ceux que tout le monde doit savoir recevoir. En 2,4 GHz : les quatre vieux
    // débits de 1 à 11 Mb/s, puis ceux de 6 à 54. En 5 et 6 GHz : de 6 à 54 seulement.
    static const uint8_t rates_2[] = { 0x82, 0x84, 0x8B, 0x96, 12, 18, 24, 36, 48, 72, 96, 108 };
    static const uint8_t rates_5[] = { 0x8C, 18, 0x98, 36, 0xB0, 72, 96, 108 };
    const uint8_t *rates = n->band == 2 ? rates_2 : rates_5;
    uint32_t count = n->band == 2 ? sizeof(rates_2) : sizeof(rates_5);
    uint32_t ssid_size = 0;
    while (ssid_size < WIFI_SSID_MAX && n->ssid[ssid_size])
        ssid_size++;
    if (HEADER_SIZE + 4 + 2 + ssid_size + 4 + count + more_size > WIFI_FRAME_MAX)
        return 0;

    uint32_t at = header(f, FRAME_ASSOC_REQUEST, station, n->bssid);
    unsigned capability = CAPABILITY_ESS | (n->security ? CAPABILITY_PRIVACY : 0);
    if (n->band == 2)
        capability |= CAPABILITY_SHORT_PREAMBLE | CAPABILITY_SHORT_SLOT;
    put16(f + at, capability);
    put16(f + at + 2, 10);              // on écoutera au moins une balise sur dix
    at += 4;
    f[at++] = ELEMENT_SSID;
    f[at++] = (uint8_t)ssid_size;
    for (uint32_t i = 0; i < ssid_size; i++)
        f[at++] = (uint8_t)n->ssid[i];
    // Un élément ne contient que huit débits : le reste va dans un second
    uint32_t first = count > 8 ? 8 : count;
    f[at++] = ELEMENT_RATES;
    f[at++] = (uint8_t)first;
    for (uint32_t i = 0; i < first; i++)
        f[at++] = rates[i];
    if (count > first) {
        f[at++] = ELEMENT_MORE_RATES;
        f[at++] = (uint8_t)(count - first);
        for (uint32_t i = first; i < count; i++)
            f[at++] = rates[i];
    }
    // La protection voulue (l'élément RSN), que donne le programme qui connecte
    for (uint32_t i = 0; i < more_size; i++)
        f[at++] = more[i];
    return at;
}

uint32_t wifi_leave_request(uint8_t *f, const uint8_t station[6], const uint8_t bssid[6])
{
    uint32_t at = header(f, FRAME_DEAUTHENTICATION, station, bssid);
    put16(f + at, 3);                   // raison 3 : c'est nous qui partons
    return at + 2;
}

int wifi_join_frame(const uint8_t *f, uint32_t size, const uint8_t station[6],
                    const uint8_t bssid[6], uint16_t *code, uint16_t *number)
{
    *code = *number = 0;
    // Une trame de gestion, de cette borne, pour nous
    if (size < HEADER_SIZE + 2 || (f[0] & 0x0C) || !same_mac(f + 4, station)
        || !same_mac(f + 10, bssid) || !same_mac(f + 16, bssid))
        return WIFI_FRAME_OTHER;
    const uint8_t *body = f + HEADER_SIZE;
    size -= HEADER_SIZE;
    switch (f[0]) {
    case FRAME_AUTHENTICATION:
        // Seulement la réponse (message 2) à notre méthode (0)
        if (size < 6 || get16(body) != 0 || get16(body + 2) != 2)
            return WIFI_FRAME_OTHER;
        *code = (uint16_t)get16(body + 4);
        return WIFI_FRAME_AUTH;
    case FRAME_ASSOC_RESPONSE:
        if (size < 6)
            return WIFI_FRAME_OTHER;
        *code = (uint16_t)get16(body + 2);
        *number = (uint16_t)(get16(body + 4) & 0x3FFF);     // les deux bits du haut sont à 1
        return WIFI_FRAME_ASSOC;
    case FRAME_DEAUTHENTICATION:
    case FRAME_DISASSOCIATION:
        *code = (uint16_t)get16(body);
        return WIFI_FRAME_LEFT;
    }
    return WIFI_FRAME_OTHER;
}

const char *wifi_refusal_text(uint16_t code)
{
    switch (code) {
    case 0:  return "accepted";
    case 10: return "the access point wants something this card cannot do";
    case 13: return "the access point refuses this way of authenticating";
    case 17: return "the access point is full";
    case 18: return "the access point wants speeds this card does not offer";
    case 40: case 41: case 42: case 43: case 45: case 46:
        return "the access point refuses the protection asked for";
    }
    return "the access point said no";
}

const char *wifi_leave_text(uint16_t code)
{
    switch (code) {
    case 2:  return "the access point no longer accepts our authentication";
    case 3:  return "the access point is going away";
    case 4:  return "the access point heard nothing from us for too long";
    case 5:  return "the access point is full";
    case 6: case 7: return "the access point did not know us any more";
    case 15: return "the key exchange took too long (wrong password?)";
    case 14: return "the access point found a wrong signature (wrong password?)";
    }
    return "the access point ended the connection";
}

// ── Le test ──
static int same_text(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int wifi_join_test(void)
{
    static const uint8_t station[6] = { 2, 0, 0, 0, 0, 2 }, other[6] = { 2, 0, 0, 0, 0, 3 };
    static const uint8_t rsn[4] = { 48, 2, 1, 0 };
    static uint8_t f[WIFI_FRAME_MAX];
    struct wifi_network box = {
        .bssid = { 2, 0, 0, 0, 0, 1 }, .ssid = "denyx-box", .band = 2, .channel = 6,
        .security = WIFI_SECURITY_WPA2,
    };
    uint16_t code, number;
    int ok = 1;

    // 1. La demande d'authentification, octet par octet
    static const uint8_t auth[30] = {
        0xB0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 1, 0, 0,
        0, 0, 1, 0, 0, 0,
    };
    ok &= wifi_auth_request(f, station, box.bssid) == sizeof(auth);
    for (unsigned i = 0; i < sizeof(auth); i++)
        ok &= f[i] == auth[i];

    // 2. La demande d'association en 2,4 GHz : douze débits en deux éléments
    uint32_t size = wifi_assoc_request(f, station, &box, rsn, sizeof(rsn));
    ok &= size == 24 + 4 + 11 + 10 + 6 + 4;
    ok &= f[0] == 0x00 && get16(f + 24) == 0x0431 && get16(f + 26) == 10;
    ok &= f[28] == 0 && f[29] == 9 && f[30] == 'd' && f[38] == 'x';
    ok &= f[39] == 1 && f[40] == 8 && f[41] == 0x82 && f[48] == 36;
    ok &= f[49] == 50 && f[50] == 4 && f[51] == 48 && f[54] == 108;
    ok &= f[55] == 48 && f[58] == 0;
    // En 5 GHz : huit débits, un seul élément, et pas les bits du 2,4 GHz
    box.band = 5;
    size = wifi_assoc_request(f, station, &box, 0, 0);
    ok &= size == 24 + 4 + 11 + 10 && get16(f + 24) == 0x0011 && f[41] == 0x8C;
    // Un réseau ouvert : pas de chiffrement annoncé. Trop d'éléments : refusé.
    box.security = 0;
    wifi_assoc_request(f, station, &box, 0, 0);
    ok &= get16(f + 24) == 0x0001;
    ok &= wifi_assoc_request(f, station, &box, f, WIFI_FRAME_MAX) == 0;

    ok &= wifi_leave_request(f, station, box.bssid) == 26 && f[0] == 0xC0 && f[24] == 3;

    // 3. Les réponses de la borne : elle écrit à `station`, depuis son adresse
    uint8_t r[40] = { 0xB0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 1 };
    r[26] = 2;                          // message 2, accepté
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_AUTH && !code;
    r[28] = 13;
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_AUTH
       && code == 13 && same_text(wifi_refusal_text(code),
                                  "the access point refuses this way of authenticating");
    // Notre propre demande (message 1), une trame coupée, une trame pour un autre
    r[26] = 1;
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_OTHER;
    r[26] = 2;
    ok &= wifi_join_frame(r, 29, station, box.bssid, &code, &number) == WIFI_FRAME_OTHER;
    ok &= wifi_join_frame(r, 30, other, box.bssid, &code, &number) == WIFI_FRAME_OTHER;
    ok &= wifi_join_frame(r, 30, station, other, &code, &number) == WIFI_FRAME_OTHER;

    r[0] = 0x10;                        // réponse d'association : capacités, code, numéro
    r[24] = 0x31, r[25] = 0x04, r[26] = 0, r[27] = 0, r[28] = 0x05, r[29] = 0xC0;
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_ASSOC
       && !code && number == 5;
    r[26] = 17;
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_ASSOC
       && code == 17;
    r[0] = 0xC0;                        // la borne nous renvoie, raison 15
    r[24] = 15, r[25] = 0;
    ok &= wifi_join_frame(r, 26, station, box.bssid, &code, &number) == WIFI_FRAME_LEFT
       && code == 15;
    r[0] = 0x08;                        // une trame de données
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_OTHER;
    r[0] = 0x80;                        // une balise
    ok &= wifi_join_frame(r, 30, station, box.bssid, &code, &number) == WIFI_FRAME_OTHER;
    return ok;
}
