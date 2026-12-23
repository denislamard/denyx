// WPA2 à mot de passe (« WPA2-PSK », chiffrement CCMP) : le calcul des clés et les
// quatre messages que la box et l'appareil échangent juste après l'association.
//
// Rien ici ne touche à la carte Wi-Fi ni au noyau : on donne à wpa_receive un
// message reçu de la box, elle rend la réponse à lui envoyer et dit quelles clés
// donner à la carte. C'est donc testable sans radio (make test-wpa).
//
// Ce n'est pas une bibliothèque compilée à part : un programme inclut wpa.c tel
// quel (voir user/bin/wpatest.c). Il faut BearSSL, pour SHA-1 et AES.
#ifndef WPA_H
#define WPA_H

#include <stddef.h>
#include <stdint.h>

#define WPA_PSK_SIZE    32
#define WPA_NONCE_SIZE  32
#define WPA_GTK_MAX     32
#define WPA_FRAME_MAX   512             // un message de WPA2 tient largement dedans

// Les trois clés tirées du mot de passe et des deux nombres aléatoires
struct wpa_keys {
    uint8_t kck[16];                    // signe les messages de l'échange
    uint8_t kek[16];                    // chiffre la clé de groupe que la box envoie
    uint8_t tk[16];                     // chiffre ensuite les trames : à donner à la carte
};

struct wpa_session {
    uint8_t psk[WPA_PSK_SIZE];
    uint8_t ap[6], station[6];          // l'adresse de la box, la nôtre
    void (*random)(uint8_t *out, size_t size);
    // Ce que la box annonce de sa protection (son élément RSN), si on veut vérifier
    // que le message 3 dit la même chose ; 0 sinon
    const uint8_t *ap_rsn;
    size_t ap_rsn_size;

    uint8_t anonce[WPA_NONCE_SIZE], snonce[WPA_NONCE_SIZE];
    struct wpa_keys keys;
    int have_keys;                      // calculées, après le message 1
    int installed;                      // la clé tk a déjà été donnée à la carte
    uint8_t replay[8];                  // le compteur du dernier message signé accepté
    int have_replay;

    // La clé de groupe : celle des trames que la box envoie à tout le monde
    uint8_t gtk[WPA_GTK_MAX];
    size_t gtk_size;
    int gtk_index;
    uint8_t gtk_counter[8];             // le numéro de sa dernière trame émise

    const char *why;                    // pourquoi le dernier message a été refusé
};

// Ce que wpa_receive demande de faire
enum {
    WPA_NOTHING,                        // message refusé ou pas pour nous : voir why
    WPA_REPLY,                          // envoyer la réponse
    WPA_CONNECTED,                      // envoyer la réponse, puis donner tk et gtk à la carte
    WPA_NEW_GROUP_KEY,                  // envoyer la réponse, puis donner la nouvelle gtk
    WPA_FAILED,                         // la box et nous ne sommes pas d'accord : abandonner
};

// Notre élément RSN, à mettre dans la demande d'association : WPA2, CCMP, mot de passe
#define WPA_RSN_SIZE 22
extern const uint8_t wpa_rsn[WPA_RSN_SIZE];

// La clé de 256 bits tirée du mot de passe et du nom du réseau. C'est long exprès
// (8192 calculs de SHA-1) : on la garde plutôt que de la recalculer.
void wpa_psk(const char *passphrase, const uint8_t *ssid, size_t ssid_size,
             uint8_t psk[WPA_PSK_SIZE]);

// Prépare un échange. `random` remplit un tampon de hasard de bonne qualité.
void wpa_start(struct wpa_session *s, const uint8_t psk[WPA_PSK_SIZE], const uint8_t ap[6],
               const uint8_t station[6], void (*random)(uint8_t *out, size_t size));

// Traite un message EAPOL reçu de la box (sans son en-tête Ethernet). `reply` doit
// faire WPA_FRAME_MAX octets. Renvoie une des valeurs WPA_... ci-dessus.
int wpa_receive(struct wpa_session *s, const uint8_t *frame, size_t size, uint8_t *reply,
                size_t *reply_size);

#endif
