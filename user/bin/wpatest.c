// make test-wpa : vérifie user/lib/wpa sans carte Wi-Fi.
//
// D'abord les calculs, avec les valeurs d'exemple de la norme IEEE 802.11 et de la
// RFC 3394. Puis un échange entier, où ce programme joue la box : il fabrique ses
// messages et vérifie nos réponses. Les clés et la signature attendues ont été
// calculées à part, avec Python (hashlib et hmac), pas avec ce code.
#include <stdio.h>
#include <string.h>

#include "../lib/wpa/wpa.c"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("  wpa: FAILED: %s\n", what);
        failures++;
    }
}

static int is_hex(const uint8_t *data, const char *hex)
{
    for (size_t i = 0; hex[2 * i]; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        if (data[i] != v)
            return 0;
    }
    return 1;
}

// Le « hasard » du test : toujours la même suite, pour retrouver les valeurs prévues
static void fixed_random(uint8_t *out, size_t size)
{
    for (size_t i = 0; i < size; i++)
        out[i] = (uint8_t)(0x40 + i);
}

// L'inverse de unwrap : ce que fait la box pour chiffrer la clé de groupe
static void wrap(const uint8_t kek[16], const uint8_t *in, size_t size, uint8_t *out)
{
    size_t n = size / 8;
    uint8_t a[8], block[16], iv[16];
    br_aes_ct_cbcenc_keys aes;
    br_aes_ct_cbcenc_init(&aes, kek, 16);
    memset(a, 0xA6, 8);
    memcpy(out + 8, in, size);
    for (int j = 0; j <= 5; j++) {
        for (size_t i = 1; i <= n; i++) {
            uint64_t t = n * (unsigned)j + i;
            memcpy(block, a, 8);
            memcpy(block + 8, out + i * 8, 8);
            memset(iv, 0, sizeof(iv));
            br_aes_ct_cbcenc_run(&aes, iv, block, sizeof(block));
            memcpy(a, block, 8);
            for (int k = 0; k < 8; k++)
                a[7 - k] ^= (uint8_t)(t >> (8 * k));
            memcpy(out + i * 8, block + 8, 8);
        }
    }
    memcpy(out, a, 8);
}

// ── La box du test ──
static const uint8_t ap[6] = { 2, 0, 0, 0, 0, 1 }, station[6] = { 2, 0, 0, 0, 0, 2 };
static uint8_t anonce[WPA_NONCE_SIZE];
static struct wpa_keys ap_keys;         // les clés que la box calcule de son côté

// Fabrique un message de la box. `gtk` : la clé de groupe à y mettre, chiffrée,
// précédée de l'élément `rsn`. Renvoie sa taille.
static size_t ap_message(uint8_t *frame, unsigned info, unsigned replay, const uint8_t *rsn,
                         const uint8_t *gtk, int gtk_index)
{
    uint8_t data[64], wrapped[72];
    size_t data_size = 0;
    if (gtk) {
        if (rsn) {
            memcpy(data, rsn, WPA_RSN_SIZE);
            data_size = WPA_RSN_SIZE;
        }
        static const uint8_t header[8] = { 0xDD, 22, 0x00, 0x0F, 0xAC, 1, 0, 0 };
        memcpy(data + data_size, header, 8);
        data[data_size + 6] = (uint8_t)gtk_index;
        memcpy(data + data_size + 8, gtk, 16);
        data_size += 24;
        if (data_size % 8) {            // le remplissage : 0xDD puis des zéros
            data[data_size++] = 0xDD;
            while (data_size % 8)
                data[data_size++] = 0;
        }
        wrap(ap_keys.kek, data, data_size, wrapped);
        data_size += 8;
    }
    size_t size = AT_DATA + data_size;
    memset(frame, 0, size);
    frame[AT_VERSION] = 2;
    frame[AT_TYPE] = EAPOL_TYPE_KEY;
    put16(frame + AT_LENGTH, (unsigned)(size - 4));
    frame[AT_DESCRIPTOR] = 2;
    put16(frame + AT_INFO, info);
    put16(frame + AT_KEY_LENGTH, 16);
    frame[AT_REPLAY + 7] = (uint8_t)replay;
    if (info & KEY_PAIRWISE)
        memcpy(frame + AT_NONCE, anonce, WPA_NONCE_SIZE);
    frame[AT_COUNTER] = 0x21;           // la box en est à sa 33e trame de groupe
    put16(frame + AT_DATA_LENGTH, (unsigned)data_size);
    memcpy(frame + AT_DATA, wrapped, data_size);
    if (info & KEY_MIC)
        sign(&ap_keys, frame, size, frame + AT_MIC);
    return size;
}

// La box vérifie une de nos réponses : signée avec ses clés, et les bons bits
static int ap_accepts(const uint8_t *reply, size_t size, unsigned info, unsigned replay)
{
    uint8_t mic[MIC_SIZE];
    if (size < AT_DATA || get16(reply + AT_INFO) != info || reply[AT_REPLAY + 7] != replay)
        return 0;
    sign(&ap_keys, reply, size, mic);
    return same(mic, reply + AT_MIC, MIC_SIZE);
}

#define MESSAGE_1   (2 | KEY_PAIRWISE | KEY_ACK)
#define MESSAGE_3   (2 | KEY_PAIRWISE | KEY_INSTALL | KEY_ACK | KEY_MIC | KEY_SECURE | KEY_ENCRYPTED)
#define MESSAGE_G   (2 | KEY_ACK | KEY_MIC | KEY_SECURE | KEY_ENCRYPTED)
#define REPLY_2     (2 | KEY_PAIRWISE | KEY_MIC)
#define REPLY_4     (2 | KEY_PAIRWISE | KEY_MIC | KEY_SECURE)
#define REPLY_G     (2 | KEY_MIC | KEY_SECURE)

int main(void)
{
    uint8_t psk[WPA_PSK_SIZE], out[64];

    // 1. Les calculs, avec les valeurs de la norme
    wpa_psk("password", (const uint8_t *)"IEEE", 4, psk);
    check(is_hex(psk, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"),
          "key from the password, first example");
    wpa_psk("ThisIsAPassword", (const uint8_t *)"ThisIsASSID", 11, out);
    check(is_hex(out, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"),
          "key from the password, second example");
    uint8_t key[20];
    memset(key, 0x0B, sizeof(key));
    prf(key, sizeof(key), "prefix", (const uint8_t *)"Hi There", 8, out, 64);
    check(is_hex(out, "bcd4c650b30b9684951829e0d75f9d54b862175ed9f00606e17d8da35402ffee"
                      "75df78c3d31e0f889f012120c0862beb67753e7439ae242edb8373698356cf5a"), "PRF");
    uint8_t kek[16], wrapped[24] = {
        0x1F, 0xA6, 0x8B, 0x0A, 0x81, 0x12, 0xB4, 0x47, 0xAE, 0xF3, 0x4B, 0xD8,
        0xFB, 0x5A, 0x7B, 0x82, 0x9D, 0x3E, 0x86, 0x23, 0x71, 0xD2, 0xCF, 0xE5,
    };
    for (int i = 0; i < 16; i++)
        kek[i] = (uint8_t)i;
    check(unwrap(kek, wrapped, 24, out) && is_hex(out, "00112233445566778899aabbccddeeff"),
          "AES key unwrap");
    wrapped[5] ^= 1;
    check(!unwrap(kek, wrapped, 24, out), "AES key unwrap refuses modified data");

    // 2. Un échange entier
    static struct wpa_session s;
    static uint8_t frame[WPA_FRAME_MAX], reply[WPA_FRAME_MAX];
    uint8_t gtk[16], gtk2[16];
    size_t size, reply_size;
    for (int i = 0; i < 32; i++)
        anonce[i] = (uint8_t)(0x10 + i);
    for (int i = 0; i < 16; i++) {
        gtk[i] = (uint8_t)(0xA0 + i);
        gtk2[i] = (uint8_t)(0xC0 + i);
    }
    wpa_start(&s, psk, ap, station, fixed_random);
    s.ap_rsn = wpa_rsn;                 // la box du test annonce la même chose que nous
    s.ap_rsn_size = WPA_RSN_SIZE;

    size = ap_message(frame, MESSAGE_1, 1, 0, 0, 0);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_REPLY, "message 1");
    check(is_hex(s.keys.kck, "ae3d5fb759d37721a2059103a8c7506e")
          && is_hex(s.keys.kek, "f379fcdb2a2ab210ea751a5287dae67a")
          && is_hex(s.keys.tk, "d3e2c4587eb3970e90e0f34dba7e2ef5"), "the three keys");
    check(reply_size == AT_DATA + WPA_RSN_SIZE
          && is_hex(reply + AT_MIC, "6230d092d79c2f62fbcd001223d282e9"), "message 2 and its signature");
    ap_keys = s.keys;                   // vérifiées juste au-dessus : la box a les mêmes
    check(ap_accepts(reply, reply_size, REPLY_2, 1), "the access point accepts message 2");

    size = ap_message(frame, MESSAGE_3, 2, wpa_rsn, gtk, 1);
    frame[AT_MIC] ^= 1;
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NOTHING && !reply_size,
          "message 3 with a wrong signature");
    frame[AT_MIC] ^= 1;
    check(wpa_receive(&s, frame, size - 1, reply, &reply_size) == WPA_NOTHING, "message 3 cut short");
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_CONNECTED, "message 3");
    check(s.gtk_size == 16 && !memcmp(s.gtk, gtk, 16) && s.gtk_index == 1
          && s.gtk_counter[0] == 0x21, "the group key");
    check(ap_accepts(reply, reply_size, REPLY_4, 2), "the access point accepts message 4");

    // La box répète son message 3 : on répond, sans redonner la clé à la carte
    size = ap_message(frame, MESSAGE_3, 3, wpa_rsn, gtk, 1);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_REPLY
          && ap_accepts(reply, reply_size, REPLY_4, 3), "message 3 repeated");
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NOTHING, "message replayed");

    // Une nouvelle clé de groupe, puis la même répétée
    size = ap_message(frame, MESSAGE_G, 4, 0, gtk2, 2);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NEW_GROUP_KEY
          && !memcmp(s.gtk, gtk2, 16) && s.gtk_index == 2
          && ap_accepts(reply, reply_size, REPLY_G, 4), "new group key");
    size = ap_message(frame, MESSAGE_G, 5, 0, gtk2, 2);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_REPLY, "group key repeated");
    size = ap_message(frame, MESSAGE_1, 6, 0, 0, 0);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NOTHING,
          "message 1 once the keys are in use");

    // 3. Ce qui doit échouer
    // La box n'annonce pas dans le message 3 ce qu'elle annonçait avant
    uint8_t other_rsn[WPA_RSN_SIZE];
    memcpy(other_rsn, wpa_rsn, WPA_RSN_SIZE);
    other_rsn[13] = 2;                  // TKIP au lieu de CCMP
    wpa_start(&s, psk, ap, station, fixed_random);
    s.ap_rsn = wpa_rsn;
    s.ap_rsn_size = WPA_RSN_SIZE;
    size = ap_message(frame, MESSAGE_1, 1, 0, 0, 0);
    wpa_receive(&s, frame, size, reply, &reply_size);
    size = ap_message(frame, MESSAGE_3, 2, other_rsn, gtk, 1);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_FAILED && !s.installed,
          "the access point changes what it announces");

    // Un mauvais mot de passe : la box refuse notre message 2, et on refuse son message 3
    wpa_psk("passw0rd", (const uint8_t *)"IEEE", 4, out);
    wpa_start(&s, out, ap, station, fixed_random);
    size = ap_message(frame, MESSAGE_1, 1, 0, 0, 0);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_REPLY
          && !ap_accepts(reply, reply_size, REPLY_2, 1), "wrong password, message 2");
    size = ap_message(frame, MESSAGE_3, 2, wpa_rsn, gtk, 1);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NOTHING && !s.installed
          && s.why, "wrong password, message 3");

    // Des messages mal faits
    memset(frame, 0xFF, sizeof(frame));
    check(wpa_receive(&s, frame, 60, reply, &reply_size) == WPA_NOTHING, "too short");
    check(wpa_receive(&s, frame, sizeof(frame), reply, &reply_size) == WPA_NOTHING, "garbage");
    size = ap_message(frame, MESSAGE_1, 7, 0, 0, 0);
    put16(frame + AT_DATA_LENGTH, 400);
    check(wpa_receive(&s, frame, size, reply, &reply_size) == WPA_NOTHING, "data longer than the message");

    if (failures)
        printf("wpa test FAILED (%d)\n", failures);
    else
        printf("wpa test passed\n");
    return failures != 0;
}
