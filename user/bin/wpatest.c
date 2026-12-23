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

#include "../lib/wpa/test_ap.h"

static const uint8_t ap[6] = { 2, 0, 0, 0, 0, 1 }, station[6] = { 2, 0, 0, 0, 0, 2 };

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
