// kernel/net/wifi.h : la partie du Wi-Fi qui ne dépend pas de la carte
//
// Chaque carte Wi-Fi a son pilote (drivers/wifi/), mais ce qui passe dans l'air est
// le même pour toutes : des trames 802.11. Ce qui les lit est donc ici, une seule
// fois, pour la carte Intel comme pour la MediaTek.
//
// Pour l'instant : la liste des réseaux trouvés par une recherche (« scan »).
#ifndef WIFI_H
#define WIFI_H

#include <stdint.h>

// struct wifi_network, WIFI_SECURITY_... : les programmes les voient aussi
// (commande wifi), ils sont donc dans common/syscall.h
#include "syscall.h"

// Vide la liste, avant une nouvelle recherche
void wifi_scan_start(void);

// Une trame 802.11 que la carte a entendue, avec le canal où elle écoutait et la
// force du signal. Si c'est l'annonce d'une borne, le réseau entre dans la liste.
// Renvoie 1 dans ce cas, 0 pour toute autre trame.
int wifi_scan_frame(const uint8_t *frame, uint32_t size, int band, int channel, int signal);

// Le nombre de réseaux dans la liste
int wifi_scan_count(void);

// La liste, du signal le plus fort au plus faible. Renvoie le nombre de réseaux
// copiés (au plus `max`).
int wifi_scan_results(struct wifi_network *out, int max);

// Le réseau de la liste dont la borne a cette adresse. Renvoie 0 s'il n'y est pas.
int wifi_scan_find(const uint8_t bssid[6], struct wifi_network *out);

// Le nom de la protection (« WPA2 », « open »...) dans `text`
void wifi_security_text(uint8_t security, char *text, int size);

// Affiche les `max` réseaux les plus forts, une ligne chacun
void wifi_scan_print(int max);

// make test-wifi-scan : fait passer de fausses annonces dans wifi_scan_frame et
// vérifie la liste. Renvoie 1 si tout est juste.
int wifi_scan_test(void);

// Les fausses annonces de ce test, seules : six réseaux entrent dans la liste.
// Renvoie 1 si chaque trame a été acceptée ou refusée comme prévu.
int wifi_scan_fake(void);

// ── S'associer à une borne (net/wifi_join.c) ──
#define WIFI_FRAME_MAX      256         // une trame d'association tient dedans

// Fabriquent les deux demandes, dans `f` (WIFI_FRAME_MAX octets), et renvoient leur
// taille. `station` : notre adresse. `more` : des éléments à ajouter à la demande
// d'association, tels quels (l'élément RSN pour WPA2). 0 si la trame serait trop longue.
uint32_t wifi_auth_request(uint8_t *f, const uint8_t station[6], const uint8_t bssid[6]);
uint32_t wifi_assoc_request(uint8_t *f, const uint8_t station[6], const struct wifi_network *n,
                            const uint8_t *more, uint32_t more_size);

// Ce qu'une trame reçue pendant ou après l'association veut dire
enum {
    WIFI_FRAME_OTHER,                   // rien pour nous
    WIFI_FRAME_AUTH,                    // la réponse à l'authentification ; code 0 : oui
    WIFI_FRAME_ASSOC,                   // la réponse à l'association ; code 0 : oui, et
                                        //     `number` est notre numéro chez la borne
    WIFI_FRAME_LEFT,                    // la borne nous renvoie ; code : la raison
};
int wifi_join_frame(const uint8_t *f, uint32_t size, const uint8_t station[6],
                    const uint8_t bssid[6], uint16_t *code, uint16_t *number);

// La trame qui dit à la borne qu'on s'en va (désauthentification). Renvoie sa taille.
uint32_t wifi_leave_request(uint8_t *f, const uint8_t station[6], const uint8_t bssid[6]);

// Un code de refus (WIFI_FRAME_AUTH, WIFI_FRAME_ASSOC) ou de renvoi (WIFI_FRAME_LEFT), en clair
const char *wifi_refusal_text(uint16_t code);
const char *wifi_leave_text(uint16_t code);

// make test-wifi-scan vérifie aussi ces trames. Renvoie 1 si tout est juste.
int wifi_join_test(void);

// ── La carte (net/wifi.c) ──
// Ce qu'un pilote donne au reste du noyau, une fois sa carte démarrée
// ── wifi_data.c : les trames de données ──
#define WIFI_DATA_HEADER 32             // l'en-tête Wi-Fi et l'enrobage, devant le paquet
// Range une trame Ethernet de `length` octets dans une trame Wi-Fi vers la borne.
// `out` a de la place pour length + 18 octets. `protect` : la carte la chiffrera.
// Renvoie la taille de la trame Wi-Fi.
uint32_t wifi_data_wrap(uint8_t *out, const uint8_t *ethernet, uint32_t length,
                        const uint8_t bssid[6], int protect);
// L'inverse, pour une trame de données reçue de la borne `bssid`, déjà déchiffrée.
// Renvoie la taille de la trame Ethernet, ou 0 si elle n'est pas pour nous.
uint32_t wifi_data_unwrap(uint8_t *out, uint32_t room, const uint8_t *frame, uint32_t size,
                          const uint8_t station[6], const uint8_t bssid[6]);
int wifi_data_test(void);

struct wifi_device {
    char driver[8];
    uint8_t mac[6];
    void *card;                         // rendu tel quel au pilote
    // Cherche les réseaux : vide la liste, puis donne chaque trame entendue à
    // wifi_scan_frame. Renvoie 0, ou ce qui ne va pas (un texte qui reste valable).
    const char *(*scan)(void *card);
    // S'associe à la borne `n` : authentification puis association, avec les
    // éléments `more` dans la demande. Renvoie 0 et notre numéro chez elle, ou ce
    // qui ne va pas. Pendant et après, le pilote donne à wifi_key_frame les messages
    // de l'échange des clés, et prévient par wifi_left si la borne nous renvoie.
    const char *(*join)(void *card, const struct wifi_network *n, const uint8_t *more,
                        uint32_t more_size, uint16_t *number);
    void (*leave)(void *card);
    // Les données passent au débit le plus lent (1) ou au choix de la carte (0) ;
    // peut manquer
    void (*set_slow)(void *card, int slow);
    // L'échange des clés. send_key_message : envoie un message à la borne.
    // set_keys : donne les clés à la carte ; avec la clé de nos trames, le réseau
    // peut passer. Renvoient 0, ou ce qui ne va pas.
    const char *(*send_key_message)(void *card, const uint8_t *message, uint32_t size);
    const char *(*set_keys)(void *card, const struct wifi_keys *keys);
    // Remplit les compteurs de struct wifi_info ; peut manquer
    void (*counts)(void *card, struct wifi_info *info);
};

// Appelées par le pilote : un message de l'échange des clés (EAPOL, sans son
// enrobage) est arrivé de la borne ; la borne nous a renvoyés (`code` : pourquoi)
void wifi_key_frame(const uint8_t *message, uint32_t size);
#define WIFI_LEFT_CARD 0xFFFF           // pas la borne : c'est la carte qui ne répond plus
void wifi_left(uint16_t code);

// Une seule carte Wi-Fi par PC : la première qui s'annonce
void wifi_register(const struct wifi_device *device);

// L'appel système SYS_WIFI. `data` est déjà une copie dans le noyau : une
// struct wifi_info pour WIFI_GET, `number` struct wifi_network pour WIFI_NETWORKS,
// une struct wifi_connect pour WIFI_CONNECT, un tampon de WIFI_KEY_MESSAGE_MAX
// octets pour WIFI_RECEIVE et WIFI_SEND (`number` : le délai ou la taille), une
// struct wifi_keys pour WIFI_SET_KEYS.
int64_t wifi_call(int action, uint64_t number, void *data);

// Pour make test-wifi-command : une fausse carte, dont la recherche « entend » les
// annonces de wifi_scan_fake
void wifi_test_device(void);

#endif
