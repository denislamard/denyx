// kernel/net/wifi_data.c : les trames de données, entre Ethernet et Wi-Fi
//
// Le reste du noyau ne connaît que les trames Ethernet (net/ethernet.c) : 14 octets
// d'en-tête, puis le paquet. Une trame de données Wi-Fi porte le même paquet, mais
// rangé autrement :
//
//   Ethernet                          Wi-Fi, de nous vers la borne
//   6  destinataire                   2  sorte de trame, drapeaux
//   6  expéditeur                     2  durée (la carte la remplit)
//   2  protocole (0x0800 : IPv4)      6  adresse 1 : qui reçoit par radio, la borne
//   paquet                            6  adresse 2 : qui émet par radio, nous
//                                     6  adresse 3 : le vrai destinataire
//                                     2  numéro de la trame (la carte le remplit)
//                                     8  AA AA 03 00 00 00, puis le protocole
//                                     paquet
//
// Dans l'autre sens, de la borne vers nous, l'adresse 1 est la nôtre (ou « tout le
// monde »), la 2 celle de la borne, la 3 celle du vrai expéditeur.
//
// Il y a trois adresses parce que la borne est un relais : on ne parle par radio
// qu'à elle, même quand le paquet est pour une autre machine du réseau.
//
// Rien ici ne dépend de la carte. Le chiffrement non plus : la carte chiffre à
// l'émission et déchiffre à la réception, le pilote dit seulement si elle a réussi.
#include "net/wifi.h"

#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"

static const uint8_t wrapping[6] = { 0xAA, 0xAA, 0x03, 0, 0, 0 };

static int same(const uint8_t *a, const uint8_t *b)
{
    for (int i = 0; i < 6; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

uint32_t wifi_data_wrap(uint8_t *out, const uint8_t *ethernet, uint32_t length,
                        const uint8_t bssid[6], int protect)
{
    if (length < 14)
        return 0;
    memset(out, 0, WIFI_DATA_HEADER);
    out[0] = 0x08;                      // données
    out[1] = (uint8_t)(0x01 | (protect ? 0x40 : 0));   // vers la borne ; chiffrée ou non
    memcpy(out + 4, bssid, 6);
    memcpy(out + 10, ethernet + 6, 6);
    memcpy(out + 16, ethernet, 6);
    memcpy(out + 24, wrapping, 6);
    memcpy(out + 30, ethernet + 12, 2);
    memcpy(out + WIFI_DATA_HEADER, ethernet + 14, length - 14);
    return length - 14 + WIFI_DATA_HEADER;
}

uint32_t wifi_data_unwrap(uint8_t *out, uint32_t room, const uint8_t *f, uint32_t size,
                          const uint8_t station[6], const uint8_t bssid[6])
{
    // Des données (pas une trame « vide », qui ne sert qu'à dire qu'on est là),
    // relayées par la borne (« From DS » seul), et par la nôtre
    if (size < 24 || (f[0] & 0x0C) != 0x08 || (f[0] & 0x40) || (f[1] & 0x03) != 0x02)
        return 0;
    if (!same(f + 10, bssid))
        return 0;
    // Pour nous, ou pour un groupe (le bit 0 du premier octet)
    if (!same(f + 4, station) && !(f[4] & 1))
        return 0;
    // Nos propres envois à tout le monde, que la borne répète comme les autres
    if (same(f + 16, station))
        return 0;
    uint32_t header = 24;
    if (f[0] & 0x80) {                  // avec la « QoS » : deux octets de plus
        if (size < 26 || (f[24] & 0x80))
            return 0;                   // plusieurs paquets dans une trame : pas géré
        header = 26;
        if (f[1] & 0x80)                // et quatre autres si ce bit est mis
            header += 4;
    }
    // Le paquet commence par l'enrobage. La carte a normalement retiré les huit
    // octets du chiffrement qui le précèdent ; on regarde aussi après, au cas où.
    for (int skip = 0; skip <= ((f[1] & 0x40) ? 8 : 0); skip += 8) {
        uint32_t at = header + (uint32_t)skip;
        if (size < at + 8 || !memory_equal(f + at, wrapping, 6))
            continue;
        uint32_t length = size - at - 8 + 14;
        if (length > room)
            return 0;
        memcpy(out, f + 4, 6);
        memcpy(out + 6, f + 16, 6);
        memcpy(out + 12, f + at + 6, 2);
        memcpy(out + 14, f + at + 8, size - at - 8);
        return length;
    }
    return 0;
}

// ── Le test ──
static int check(int ok, const char *what)
{
    if (!ok)
        kprintf("wifi data test: %s: FAILED\n", what);
    return ok;
}

int wifi_data_test(void)
{
    static const uint8_t us[6] = { 2, 0, 0, 0, 0, 0x99 }, box[6] = { 2, 3, 4, 5, 6, 1 };
    static const uint8_t other[6] = { 2, 0, 0, 0, 0, 0x42 };
    uint8_t ethernet[64], frame[96], back[96];
    int ok = 1;
    // Un paquet IPv4 de nous vers une autre machine
    memcpy(ethernet, other, 6);
    memcpy(ethernet + 6, us, 6);
    ethernet[12] = 0x08;
    ethernet[13] = 0x00;
    for (int i = 14; i < 64; i++)
        ethernet[i] = (uint8_t)i;
    uint32_t size = wifi_data_wrap(frame, ethernet, 64, box, 1);
    ok &= check(size == 64 - 14 + WIFI_DATA_HEADER && frame[0] == 0x08 && frame[1] == 0x41
                && same(frame + 4, box) && same(frame + 10, us) && same(frame + 16, other)
                && frame[24] == 0xAA && frame[30] == 0x08 && frame[31] == 0x00
                && frame[32] == 14 && frame[size - 1] == 63, "wrap");
    ok &= check(wifi_data_wrap(frame, ethernet, 64, box, 0) && frame[1] == 0x01, "wrap, clear");

    // Le même paquet dans l'autre sens : de l'autre machine vers nous, par la borne
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x08;
    frame[1] = 0x42;
    memcpy(frame + 4, us, 6);
    memcpy(frame + 10, box, 6);
    memcpy(frame + 16, other, 6);
    memcpy(frame + 24, wrapping, 6);
    frame[30] = 0x08;
    memcpy(frame + 32, ethernet + 14, 50);
    size = wifi_data_unwrap(back, sizeof(back), frame, 82, us, box);
    ok &= check(size == 64 && same(back, us) && same(back + 6, other) && back[12] == 0x08
                && back[13] == 0 && memory_equal(back + 14, ethernet + 14, 50), "unwrap");
    ok &= check(!wifi_data_unwrap(back, 60, frame, 82, us, box), "unwrap, no room");
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 82, other, box),
                "unwrap, for another station");
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 82, us, other),
                "unwrap, from another access point");
    frame[4] = 0xFF;                    // à tout le monde
    ok &= check(wifi_data_unwrap(back, sizeof(back), frame, 82, us, box) == 64 && back[0] == 0xFF,
                "unwrap, broadcast");
    memcpy(frame + 16, us, 6);          // notre propre envoi, répété par la borne
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 82, us, box), "unwrap, our echo");
    memcpy(frame + 16, other, 6);
    frame[1] = 0x41;                    // vers la borne : pas pour nous
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 82, us, box), "unwrap, to the AP");
    frame[1] = 0x42;
    frame[0] = 0x48;                    // une trame vide
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 82, us, box), "unwrap, null");

    // Avec la « QoS », et les huit octets du chiffrement laissés devant
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x88;
    frame[1] = 0x42;
    memcpy(frame + 4, us, 6);
    memcpy(frame + 10, box, 6);
    memcpy(frame + 16, other, 6);
    memcpy(frame + 26 + 8, wrapping, 6);
    frame[26 + 8 + 6] = 0x08;
    frame[26 + 8 + 7] = 0x06;
    memcpy(frame + 26 + 16, ethernet + 14, 28);
    size = wifi_data_unwrap(back, sizeof(back), frame, 26 + 16 + 28, us, box);
    ok &= check(size == 42 && back[13] == 0x06 && memory_equal(back + 14, ethernet + 14, 28),
                "unwrap, QoS and cipher header");
    frame[24] = 0x80;                   // plusieurs paquets dans la trame
    ok &= check(!wifi_data_unwrap(back, sizeof(back), frame, 70, us, box), "unwrap, A-MSDU");
    return ok;
}
