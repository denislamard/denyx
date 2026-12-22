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

#define WIFI_SSID_MAX       32
#define WIFI_NETWORKS_MAX   64

// La protection d'un réseau : plusieurs bits à la fois sont possibles (une box
// annonce souvent WPA2 et WPA3 ensemble)
#define WIFI_SECURITY_WEP        (1u << 0)  // l'ancêtre, cassé depuis longtemps
#define WIFI_SECURITY_WPA        (1u << 1)  // WPA 1 (TKIP)
#define WIFI_SECURITY_WPA2       (1u << 2)  // WPA2 avec un mot de passe
#define WIFI_SECURITY_WPA3       (1u << 3)  // WPA3 avec un mot de passe (SAE)
#define WIFI_SECURITY_ENTERPRISE (1u << 4)  // un compte par personne (802.1X)
#define WIFI_SECURITY_OWE        (1u << 5)  // chiffré sans mot de passe

struct wifi_network {
    uint8_t bssid[6];                   // l'adresse MAC de la borne
    char    ssid[WIFI_SSID_MAX + 1];    // le nom du réseau ; vide s'il est caché
    uint8_t band;                       // 2, 5 ou 6 (GHz)
    uint8_t channel;
    int8_t  signal;                     // en dBm : -40 très fort, -90 à peine audible
    uint8_t security;                   // WIFI_SECURITY_..., 0 = réseau ouvert
};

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

// Le nom de la protection (« WPA2 », « open »...) dans `text`
void wifi_security_text(uint8_t security, char *text, int size);

// Affiche les `max` réseaux les plus forts, une ligne chacun
void wifi_scan_print(int max);

// make test-wifi-scan : fait passer de fausses annonces dans wifi_scan_frame et
// vérifie la liste. Renvoie 1 si tout est juste.
int wifi_scan_test(void);

#endif
