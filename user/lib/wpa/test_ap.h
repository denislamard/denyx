// Une fausse box pour les tests de l'échange WPA2 : elle fabrique ses messages et
// vérifie les nôtres. À inclure après wpa.c, dont elle reprend les fonctions
// internes (make test-wpa, make test-wifi-command).
#ifndef WPA_TEST_AP_H
#define WPA_TEST_AP_H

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

#endif
