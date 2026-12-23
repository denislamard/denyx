// kernel/net/wifi_scan.c : la liste des réseaux Wi-Fi entendus
//
// Une borne Wi-Fi (la box) crie son existence environ dix fois par seconde : c'est
// une trame « beacon » (balise). Elle répond aussi à qui demande « qui est là ? »
// par une trame « probe response », qui a la même forme. Chercher les réseaux,
// c'est écouter chaque canal un moment et lire ces annonces.
//
// Une trame 802.11 de gestion :
//
//   2    frame control : le type de trame. Les bits 2-3 valent 0 pour « gestion »,
//        les bits 4-7 valent 8 pour une balise, 5 pour une probe response
//   2    durée
//   6    destinataire (ff:ff:ff:ff:ff:ff pour une balise : tout le monde)
//   6    émetteur
//   6    BSSID : l'adresse MAC de la borne, qui identifie le réseau
//   2    numéro de séquence
//   ── puis, pour une annonce ──
//   8    l'heure de la borne
//   2    intervalle entre deux balises
//   2    capacités : le bit 4 (« privacy ») dit que le réseau est chiffré
//   ...  des éléments « numéro, longueur, valeur ». Ceux qu'on lit :
//          0    le nom du réseau (SSID), 32 octets au plus ; vide ou rempli de
//               zéros si la borne le cache
//          3    le canal (DS Parameter Set)
//          48   RSN : WPA2 et WPA3. Sa liste « AKM » dit comment on prouve qu'on
//               a le droit d'entrer : mot de passe (WPA2), SAE (WPA3), compte...
//          61   HT Operation : son premier octet est aussi le canal
//          221  élément « maison » d'un fabricant. Celui de Microsoft
//               (00:50:f2, type 1) est l'ancien WPA.
//
// Tous les nombres sont en petit-boutiste. Rien ici ne fait confiance à la trame :
// elle vient de l'air, n'importe qui peut en émettre une fausse.
#include "net/wifi.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "sync/spinlock.h"

#define HEADER_SIZE     24
#define FIXED_SIZE      12              // heure, intervalle, capacités
#define CAPABILITY_AT   10              // dans la partie fixe
#define CAPABILITY_PRIVACY 0x0010

#define ELEMENT_SSID    0
#define ELEMENT_DS      3
#define ELEMENT_RSN     48
#define ELEMENT_HT_OPERATION 61
#define ELEMENT_VENDOR  221

static struct wifi_network networks[WIFI_NETWORKS_MAX];
static int network_count;
static struct spinlock lock;            // la liste sera lue par la commande wifi

static int same_bytes(const uint8_t *a, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static uint16_t little16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

void wifi_scan_start(void)
{
    uint64_t flags = spin_lock(&lock);
    network_count = 0;
    spin_unlock(&lock, flags);
}

// ── Lire la protection ──
// Une « suite » tient sur 4 octets : 3 pour l'organisme, 1 pour le numéro
static const uint8_t oui_ieee[3] = { 0x00, 0x0F, 0xAC };
static const uint8_t oui_microsoft[3] = { 0x00, 0x50, 0xF2 };

// La liste AKM d'un élément RSN ou WPA. `p` pointe après le numéro de version :
// suite de groupe (4), nombre de suites de chiffrement (2) et ces suites, nombre de
// suites AKM (2) et ces suites. Une liste coupée s'arrête là où elle est coupée.
static uint8_t read_akm_list(const uint8_t *p, int size, const uint8_t *oui, int wpa1)
{
    if (size < 4 + 2)                   // pas de liste : par défaut, c'est un compte
        return wpa1 ? WIFI_SECURITY_WPA : WIFI_SECURITY_ENTERPRISE;
    int ciphers = little16(p + 4);
    p += 6;
    size -= 6;
    if (ciphers > size / 4 || size - ciphers * 4 < 2)
        return wpa1 ? WIFI_SECURITY_WPA : WIFI_SECURITY_ENTERPRISE;
    p += ciphers * 4;
    size -= ciphers * 4;
    int count = little16(p);
    p += 2;
    size -= 2;
    uint8_t security = 0;
    for (int i = 0; i < count && size >= 4; i++, p += 4, size -= 4) {
        if (!same_bytes(p, oui, 3))
            continue;
        if (wpa1) {
            security |= p[3] == 2 ? WIFI_SECURITY_WPA : WIFI_SECURITY_ENTERPRISE;
            continue;
        }
        switch (p[3]) {
        case 2: case 4: case 6:         // mot de passe (PSK), ses variantes
            security |= WIFI_SECURITY_WPA2;
            break;
        case 8: case 9: case 24: case 25:   // SAE
            security |= WIFI_SECURITY_WPA3;
            break;
        case 18:
            security |= WIFI_SECURITY_OWE;
            break;
        default:                        // 1, 3, 5, 11... : 802.1X
            security |= WIFI_SECURITY_ENTERPRISE;
        }
    }
    return security;
}

// ── Une trame ──
int wifi_scan_frame(const uint8_t *frame, uint32_t size, int band, int channel, int signal)
{
    if (size < HEADER_SIZE + FIXED_SIZE)
        return 0;
    uint16_t control = little16(frame);
    int type = control >> 2 & 3, subtype = control >> 4 & 0xF;
    if (type != 0 || (subtype != 8 && subtype != 5))
        return 0;
    uint32_t at = HEADER_SIZE;
    if (control & 0x8000)               // un champ de 4 octets en plus, très rare
        at += 4;
    if (size < at + FIXED_SIZE)
        return 0;

    struct wifi_network found;
    memset(&found, 0, sizeof(found));
    memcpy(found.bssid, frame + 16, 6);
    int privacy = little16(frame + at + CAPABILITY_AT) & CAPABILITY_PRIVACY;
    at += FIXED_SIZE;

    int announced = 0;                  // le canal que la borne annonce elle-même
    while (size - at >= 2) {
        int id = frame[at], length = frame[at + 1];
        const uint8_t *value = frame + at + 2;
        if ((uint32_t)length > size - at - 2)
            break;                      // élément coupé : on garde ce qu'on a lu
        at += 2 + length;

        if (id == ELEMENT_SSID && length <= WIFI_SSID_MAX && !found.ssid[0]) {
            for (int i = 0; i < length && value[i]; i++)
                found.ssid[i] = value[i] < 0x20 || value[i] == 0x7F ? '?' : (char)value[i];
        } else if (id == ELEMENT_DS && length >= 1) {
            announced = value[0];
        } else if (id == ELEMENT_HT_OPERATION && length >= 1 && !announced) {
            announced = value[0];
        } else if (id == ELEMENT_RSN && length >= 2) {
            found.security |= read_akm_list(value + 2, length - 2, oui_ieee, 0);
        } else if (id == ELEMENT_VENDOR && length >= 6 && same_bytes(value, oui_microsoft, 3)
                   && value[3] == 1) {
            found.security |= read_akm_list(value + 6, length - 6, oui_microsoft, 1);
        }
    }
    if (privacy && !found.security)
        found.security = WIFI_SECURITY_WEP;

    // On entend aussi les bornes des canaux voisins : le canal qu'elles annoncent
    // est plus sûr que celui où la carte écoutait
    if (announced && band != 6) {
        channel = announced;
        band = announced <= 14 ? 2 : 5;
    }
    found.band = (uint8_t)band;
    found.channel = (uint8_t)channel;
    found.signal = (int8_t)(signal < -127 ? -127 : signal > 0 ? 0 : signal);

    uint64_t flags = spin_lock(&lock);
    struct wifi_network *n = 0;
    for (int i = 0; i < network_count && !n; i++)
        if (same_bytes(networks[i].bssid, found.bssid, 6))
            n = &networks[i];
    if (!n && network_count < WIFI_NETWORKS_MAX) {
        n = &networks[network_count++];
        *n = found;
    } else if (n) {
        // Déjà entendue : on garde le meilleur signal, et son nom si on ne l'avait pas
        if (found.signal > n->signal) {
            n->signal = found.signal;
            n->band = found.band;
            n->channel = found.channel;
        }
        if (!n->ssid[0])
            memcpy(n->ssid, found.ssid, sizeof(n->ssid));
        n->security |= found.security;
    }
    spin_unlock(&lock, flags);
    return 1;
}

int wifi_scan_count(void)
{
    uint64_t flags = spin_lock(&lock);
    int count = network_count;
    spin_unlock(&lock, flags);
    return count;
}

int wifi_scan_find(const uint8_t bssid[6], struct wifi_network *out)
{
    int found = 0;
    uint64_t flags = spin_lock(&lock);
    for (int i = 0; i < network_count && !found; i++) {
        if (same_bytes(networks[i].bssid, bssid, 6)) {
            *out = networks[i];
            found = 1;
        }
    }
    spin_unlock(&lock, flags);
    return found;
}

int wifi_scan_results(struct wifi_network *out, int max)
{
    uint64_t flags = spin_lock(&lock);
    int count = network_count < max ? network_count : max;
    // Un tri par insertion : chaque réseau va se placer parmi ceux déjà rangés
    int kept = 0;
    for (int i = 0; i < network_count; i++) {
        int at = kept;
        while (at > 0 && out[at - 1].signal < networks[i].signal)
            at--;
        if (at >= count)
            continue;                   // plus faible que tous ceux qu'on garde
        int last = kept < count ? kept : count - 1;
        for (int j = last; j > at; j--)
            out[j] = out[j - 1];
        out[at] = networks[i];
        if (kept < count)
            kept++;
    }
    spin_unlock(&lock, flags);
    return kept;
}

static int append(char *text, int size, int at, const char *word)
{
    if (at && at < size - 1)
        text[at++] = '/';
    for (; *word && at < size - 1; word++)
        text[at++] = *word;
    text[at] = 0;
    return at;
}

void wifi_security_text(uint8_t security, char *text, int size)
{
    static const struct {
        uint8_t bit;
        const char *name;
    } names[] = {
        { WIFI_SECURITY_WEP, "WEP" },   { WIFI_SECURITY_WPA, "WPA" },
        { WIFI_SECURITY_WPA2, "WPA2" }, { WIFI_SECURITY_WPA3, "WPA3" },
        { WIFI_SECURITY_ENTERPRISE, "802.1X" }, { WIFI_SECURITY_OWE, "OWE" },
    };
    int at = 0;
    text[0] = 0;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (security & names[i].bit)
            at = append(text, size, at, names[i].name);
    if (!at)
        append(text, size, 0, "open");
}

void wifi_scan_print(int max)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];     // trop gros pour la pile
    if (max > WIFI_NETWORKS_MAX)
        max = WIFI_NETWORKS_MAX;
    int count = wifi_scan_results(list, max);
    for (int i = 0; i < count; i++) {
        const struct wifi_network *n = &list[i];
        char security[32];
        wifi_security_text(n->security, security, sizeof(security));
        kprintf("  wifi: %4d dBm  ch %3u (%s GHz)  %-9s  %s  %02x:%02x:%02x:%02x:%02x:%02x\n",
                n->signal, n->channel, n->band == 2 ? "2.4" : n->band == 6 ? "6" : "5",
                security, n->ssid[0] ? n->ssid : "(hidden)", n->bssid[0], n->bssid[1],
                n->bssid[2], n->bssid[3], n->bssid[4], n->bssid[5]);
    }
    int more = wifi_scan_count() - count;
    if (more > 0)
        kprintf("  wifi: ... and %d weaker ones\n", more);
}

// ── Le test ──
// Fabrique une annonce. `akm` : les numéros de la liste AKM de l'élément RSN, finie
// par 0 ; `ds` : 1 pour annoncer le canal par l'élément 3, 0 par l'élément 61.
// Renvoie la taille de la trame.
static uint32_t make_frame(uint8_t *f, int probe_response, uint8_t last_mac_byte,
                           const char *ssid, int ssid_length, int channel, int ds, int privacy,
                           const uint8_t *akm, int wpa1)
{
    uint32_t at = 0;
    memset(f, 0, HEADER_SIZE + FIXED_SIZE);
    f[0] = probe_response ? 0x50 : 0x80;
    memset(f + 4, 0xFF, 6);
    for (int i = 0; i < 6; i++)
        f[10 + i] = f[16 + i] = (uint8_t)(i < 5 ? 0x02 + i : last_mac_byte);
    at = HEADER_SIZE;
    f[at + 8] = 100;                    // une balise toutes les 100 unités de temps
    f[at + CAPABILITY_AT] = (uint8_t)(0x01 | (privacy ? CAPABILITY_PRIVACY : 0));
    at += FIXED_SIZE;

    f[at++] = ELEMENT_SSID;
    f[at++] = (uint8_t)ssid_length;
    for (int i = 0; i < ssid_length; i++)
        f[at++] = ssid ? (uint8_t)ssid[i] : 0;
    f[at++] = ds ? ELEMENT_DS : ELEMENT_HT_OPERATION;
    f[at++] = 1;
    f[at++] = (uint8_t)channel;
    if (akm) {
        int count = 0;
        while (akm[count])
            count++;
        f[at++] = ELEMENT_RSN;
        f[at++] = (uint8_t)(2 + 4 + 2 + 4 + 2 + 4 * count);
        f[at++] = 1;                    // version
        f[at++] = 0;
        memcpy(f + at, oui_ieee, 3);    // suite de groupe : CCMP
        f[at + 3] = 4;
        at += 4;
        f[at++] = 1;                    // une suite de chiffrement : CCMP
        f[at++] = 0;
        memcpy(f + at, oui_ieee, 3);
        f[at + 3] = 4;
        at += 4;
        f[at++] = (uint8_t)count;
        f[at++] = 0;
        for (int i = 0; i < count; i++, at += 4) {
            memcpy(f + at, oui_ieee, 3);
            f[at + 3] = akm[i];
        }
    }
    if (wpa1) {
        f[at++] = ELEMENT_VENDOR;
        f[at++] = 4 + 2 + 4 + 2 + 4 + 2 + 4;
        memcpy(f + at, oui_microsoft, 3);
        f[at + 3] = 1;
        at += 4;
        f[at++] = 1;                    // version
        f[at++] = 0;
        memcpy(f + at, oui_microsoft, 3);   // groupe : TKIP
        f[at + 3] = 2;
        at += 4;
        f[at++] = 1;
        f[at++] = 0;
        memcpy(f + at, oui_microsoft, 3);
        f[at + 3] = 2;
        at += 4;
        f[at++] = 1;
        f[at++] = 0;
        memcpy(f + at, oui_microsoft, 3);   // AKM : mot de passe
        f[at + 3] = 2;
        at += 4;
    }
    return at;
}

static int same_text(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static int check(const struct wifi_network *n, uint8_t last_mac_byte, const char *ssid, int band,
                 int channel, int signal, uint8_t security)
{
    return n->bssid[5] == last_mac_byte && same_text(n->ssid, ssid) && n->band == band
        && n->channel == channel && n->signal == signal && n->security == security;
}

int wifi_scan_fake(void)
{
    static uint8_t f[256];
    static const uint8_t psk[] = { 2, 0 }, psk_sae[] = { 2, 8, 0 }, account[] = { 1, 0 };
    int ok = 1;

    // 1. Une box : WPA2 et WPA3, canal 6. Entendue sur le canal 5, où la carte écoutait.
    uint32_t size = make_frame(f, 0, 0x01, "denyx-box", 9, 6, 1, 1, psk_sae, 0);
    ok &= wifi_scan_frame(f, size, 2, 5, -50);
    // 2. Un réseau ouvert
    size = make_frame(f, 0, 0x02, "cafe", 4, 11, 1, 0, 0, 0);
    ok &= wifi_scan_frame(f, size, 2, 11, -70);
    // 3. Un nom caché (huit zéros), en 5 GHz, canal annoncé par l'élément 61
    size = make_frame(f, 0, 0x03, 0, 8, 36, 0, 1, psk, 0);
    ok &= wifi_scan_frame(f, size, 5, 36, -60);
    // 4. Chiffré mais sans élément RSN ni WPA : c'est du WEP
    size = make_frame(f, 0, 0x04, "old", 3, 1, 1, 1, 0, 0);
    ok &= wifi_scan_frame(f, size, 2, 1, -80);
    // 5. La box du 1 répond à une question, de plus près : pas de doublon
    size = make_frame(f, 1, 0x01, "denyx-box", 9, 6, 1, 1, psk_sae, 0);
    ok &= wifi_scan_frame(f, size, 2, 6, -40);
    // 6. WPA et WPA2 ensemble
    size = make_frame(f, 0, 0x06, "mixed", 5, 3, 1, 1, psk, 1);
    ok &= wifi_scan_frame(f, size, 2, 3, -75);
    // 7. Un réseau d'entreprise, dont la trame est coupée au milieu du dernier
    //    élément : il entre quand même, avec ce qui a été lu avant
    size = make_frame(f, 0, 0x07, "work", 4, 44, 1, 1, account, 1);
    ok &= wifi_scan_frame(f, size - 5, 5, 44, -90);
    // 8. Ce qui n'est pas une annonce est refusé : une trame de données, une
    //    balise trop courte
    size = make_frame(f, 0, 0x08, "data", 4, 1, 1, 0, 0, 0);
    f[0] = 0x08;
    ok &= !wifi_scan_frame(f, size, 2, 1, -30);
    f[0] = 0x80;
    ok &= !wifi_scan_frame(f, HEADER_SIZE + FIXED_SIZE - 1, 2, 1, -30);
    return ok;
}

int wifi_scan_test(void)
{
    static struct wifi_network list[8];
    wifi_scan_start();
    int ok = wifi_scan_fake();

    ok &= wifi_scan_results(list, 8) == 6;
    ok &= check(&list[0], 0x01, "denyx-box", 2, 6, -40, WIFI_SECURITY_WPA2 | WIFI_SECURITY_WPA3);
    ok &= check(&list[1], 0x03, "", 5, 36, -60, WIFI_SECURITY_WPA2);
    ok &= check(&list[2], 0x02, "cafe", 2, 11, -70, 0);
    ok &= check(&list[3], 0x06, "mixed", 2, 3, -75, WIFI_SECURITY_WPA | WIFI_SECURITY_WPA2);
    ok &= check(&list[4], 0x04, "old", 2, 1, -80, WIFI_SECURITY_WEP);
    ok &= check(&list[5], 0x07, "work", 5, 44, -90, WIFI_SECURITY_ENTERPRISE);
    // Ne demander que les deux plus forts
    ok &= wifi_scan_results(list, 2) == 2 && list[0].bssid[5] == 0x01 && list[1].bssid[5] == 0x03;
    char text[32];
    wifi_security_text(WIFI_SECURITY_WPA2 | WIFI_SECURITY_WPA3, text, sizeof(text));
    ok &= same_text(text, "WPA2/WPA3");
    wifi_security_text(0, text, sizeof(text));
    ok &= same_text(text, "open");
    // Les trames de l'association (net/wifi_join.c) et des données (net/wifi_data.c)
    if (!wifi_join_test() || !wifi_data_test()) {
        kprintf("  wifi: join or data frames test FAILED\n");
        ok = 0;
    }
    return ok;
}
