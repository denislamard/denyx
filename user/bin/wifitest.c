// make test-wifi-command : l'appel système SYS_WIFI et la commande wifi, avec la
// fausse carte du noyau (net/wifi.c), dont la recherche « entend » six réseaux
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/network.h>

// Pour jouer la borne pendant l'échange des clés : le calcul WPA2 et la fausse box
#include "../lib/wpa/wpa.c"
#include "../lib/wpa/test_ap.h"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("  wifi: FAILED: %s\n", what);
        failures++;
    }
}

// Attend le prochain message de clé que la fausse carte a « émis ». Renvoie sa
// taille, 0 s'il ne vient pas.
static int take(uint8_t *message, int ms)
{
    for (int waited = 0; waited < ms; waited += 10) {
        int size = wifi(WIFI_TEST_TAKE, 0, message);
        if (size)
            return size > 0 ? size : 0;
        usleep(10000);
    }
    return 0;
}

// Joue la borne face à la commande wifi, qui tourne dans un autre processus : les
// messages 1 et 3, et la vérification des réponses 2 et 4. Renvoie 1 si l'échange
// est allé au bout. Comme une vraie borne, elle se tait si le mot de passe est faux.
static int play_access_point(const uint8_t *psk, const uint8_t *bssid, const uint8_t *station,
                             const uint8_t *gtk)
{
    static uint8_t frame[WPA_FRAME_MAX], got[WIFI_KEY_MESSAGE_MAX];
    static struct wpa_session side;     // pour calculer les clés du côté de la borne
    struct wifi_info info;
    int associated = 0;
    for (int i = 0; i < 500 && !associated; i++) {
        associated = wifi(WIFI_GET, 0, &info) == 1 && info.associated;
        if (!associated)
            usleep(10000);
    }
    if (!associated)
        return 0;
    for (int i = 0; i < WPA_NONCE_SIZE; i++)
        anonce[i] = (uint8_t)(0x10 + i);
    size_t size = ap_message(frame, MESSAGE_1, 1, 0, 0, 0);
    wifi(WIFI_TEST_GIVE, (long)size, frame);
    int n = take(got, 3000);
    if (n < AT_DATA)
        return 0;
    wpa_start(&side, psk, bssid, station, 0);
    memcpy(side.anonce, anonce, WPA_NONCE_SIZE);
    memcpy(side.snonce, got + AT_NONCE, WPA_NONCE_SIZE);
    derive_keys(&side);
    ap_keys = side.keys;
    if (!ap_accepts(got, (size_t)n, REPLY_2, 1))
        return 0;                       // mauvais mot de passe : la borne ne répond pas
    size = ap_message(frame, MESSAGE_3, 2, wpa_rsn, gtk, 2);
    wifi(WIFI_TEST_GIVE, (long)size, frame);
    n = take(got, 3000);
    return n >= AT_DATA && ap_accepts(got, (size_t)n, REPLY_4, 2);
}

// La ligne de wlan0 dans /proc/network contient-elle ce texte ? On attend un peu :
// le noyau apprend avec un temps de retard que la carte a, ou n'a plus, de réseau.
static int wlan0_shows(const char *text)
{
    for (int i = 0; i < 100; i++) {
        char line[256];
        int found = 0;
        FILE *file = fopen("/proc/network", "r");
        while (file && !found && fgets(line, sizeof(line), file))
            found = !strncmp(line, "wlan0 ", 6) && strstr(line, text);
        if (file)
            fclose(file);
        if (found)
            return 1;
        usleep(20000);
    }
    return 0;
}

// Lance une commande dans un autre processus, joue la borne pendant ce temps, puis
// attend la commande. `*exchanged` : l'échange est-il allé au bout. `stays` : la
// commande ne finit qu'avec la connexion (wifi auto) ; on la laisse se connecter,
// puis on quitte la borne. Renvoie le code de sortie de la commande.
static int with_access_point(const char *command, const uint8_t *psk, const uint8_t *bssid,
                             const uint8_t *station, const uint8_t *gtk, int *exchanged,
                             int stays)
{
    int status = -1;
    fflush(stdout);
    pid_t child = fork();
    if (child < 0)
        return -1;
    if (!child)
        _exit(system(command) ? 1 : 0);
    *exchanged = play_access_point(psk, bssid, station, gtk);
    if (stays) {
        *exchanged = *exchanged && wlan0_shows(" up 192.168.77.2/24 ");
        usleep(300000);                 // le temps qu'elle affiche son adresse
        system("wifi disconnect");
    }
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(void)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];
    struct wifi_info info;
    check(wifi(WIFI_GET, 0, &info) == 1 && !strcmp(info.driver, "test") && info.mac[5] == 0x99
          && !info.problem[0], "the card");
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 0, "no network before a search");
    check(wifi(WIFI_SCAN, 0, 0) == 6, "search");
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 6, "the list");
    check(!strcmp(list[0].ssid, "denyx-box") && list[0].signal == -40 && list[0].channel == 6
          && list[0].security == (WIFI_SECURITY_WPA2 | WIFI_SECURITY_WPA3), "the strongest network");
    check(!list[1].ssid[0] && list[1].band == 5, "the hidden network");
    check(wifi(WIFI_NETWORKS, 2, list) == 2, "only two places");
    check(wifi(WIFI_NETWORKS, 6, (void *)8) < 0, "a bad address");
    check(wifi(99, 0, 0) < 0, "an unknown action");
    check(system("wifi") == 0, "wifi");
    check(system("wifi scan") == 0, "wifi scan");
    check(system("wifi connect") != 0, "wifi connect without a name");

    // S'associer : le test tourne en root. La fausse borne « denyx-box » accepte.
    struct wifi_connect request;
    memset(&request, 0, sizeof(request));
    memcpy(request.bssid, list[0].bssid, 6);
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 6, "the list again");
    memcpy(request.bssid, list[0].bssid, 6);
    check(wifi(WIFI_CONNECT, 0, &request) == 0, "join");
    check(wifi(WIFI_GET, 0, &info) == 1 && info.associated && info.number == 5
          && !strcmp(info.network.ssid, "denyx-box") && info.frames_sent == 2
          && info.key_messages == 1, "associated");
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "join twice");
    check(wifi(WIFI_SCAN, 0, 0) < 0, "no search while associated");
    // Sans borne en face, pas de message de clé ; et ces appels demandent d'être associé
    uint8_t message[WIFI_KEY_MESSAGE_MAX] = { 1, 2, 3, 4 };
    check(wifi(WIFI_RECEIVE, 20, message) == 0, "no key message");
    check(wifi(WIFI_SEND, 4, message) == 0 && wifi(WIFI_TEST_TAKE, 0, message) == 4,
          "a key message sent");
    check(wifi(WIFI_SEND, WIFI_KEY_MESSAGE_MAX + 1, message) < 0, "a key message too long");
    check(wifi(WIFI_DISCONNECT, 0, 0) == 0, "leave");
    check(wifi(WIFI_RECEIVE, 20, message) < 0 && wifi(WIFI_SEND, 4, message) < 0
          && wifi(WIFI_SET_KEYS, 0, &request) < 0, "no key exchange when not associated");
    check(wifi(WIFI_GET, 0, &info) == 1 && !info.associated, "not associated any more");
    // Une borne qui refuse, une borne inconnue, des éléments trop longs
    memcpy(request.bssid, list[2].bssid, 6);
    check(wifi(WIFI_CONNECT, 0, &request) < 0 && wifi(WIFI_GET, 0, &info) == 1
          && !info.associated && !strcmp(info.problem, "the access point is full"),
          "an access point that refuses");
    request.bssid[5] = 0x77;
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "an unknown access point");
    memcpy(request.bssid, list[0].bssid, 6);
    request.elements_size = WIFI_ELEMENTS_MAX + 1;
    check(wifi(WIFI_CONNECT, 0, &request) < 0, "too many elements");
    // La commande : « cafe » est ouvert, « nowhere » n'existe pas, « mixed » est en
    // WPA2 mais sa fausse borne refuse ; par numéro, 2 cache son nom, 3 est ouvert,
    // 7 n'existe pas
    check(system("wifi connect cafe") != 0, "wifi connect to an open network");
    check(system("wifi connect nowhere") != 0, "wifi connect to an unknown network");
    check(system("echo denyx-password | wifi connect mixed") != 0, "wifi connect, refused");
    check(system("wifi disconnect") == 0 && system("wifi") == 0, "wifi disconnect");
    check(system("wifi scan") == 0 && system("wifi connect 2") != 0,
          "wifi connect to a hidden network");
    check(system("wifi connect 3") != 0, "wifi connect by number to an open network");
    check(system("wifi connect 7") != 0 && system("wifi connect 0") != 0,
          "wifi connect with a number out of the list");
    check(system("echo short | wifi connect 1") != 0, "a password too short");

    // Se connecter pour de bon : l'échange des clés, ce programme jouant la borne
    uint8_t psk[WPA_PSK_SIZE], gtk[16];
    struct wifi_keys keys;
    struct stat saved;
    int exchanged = 0;
    wpa_psk("denyx-password", (const uint8_t *)"denyx-box", 9, psk);
    for (int i = 0; i < 16; i++)
        gtk[i] = (uint8_t)(0xA0 + i);
    check(wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list) == 6 && wifi(WIFI_GET, 0, &info) == 1,
          "the list and the card");
    check(system("wifi forget") == 0 && stat("/etc/wifi.conf", &saved) < 0, "wifi forget");
    check(with_access_point("echo denyx-password | wifi connect 1", psk, list[0].bssid, info.mac,
                            gtk, &exchanged, 0) == 0 && exchanged,
          "wifi connect with the password");
    check(wifi(WIFI_TEST_KEYS, 0, &keys) == 0 && keys.set_pairwise && keys.set_group
          && !memcmp(keys.pairwise, ap_keys.tk, 16) && !memcmp(keys.group, gtk, 16)
          && keys.group_index == 2, "the keys given to the card");
    check(stat("/etc/wifi.conf", &saved) == 0 && (saved.st_mode & 0777) == 0600,
          "the network is kept, for root only");
    // On reste connecté, et wlan0 a du réseau
    check(wifi(WIFI_GET, 0, &info) == 1 && info.connected && system("wifi") == 0
          && wlan0_shows(" up 192.168.77.2/24 "), "connected, wlan0 is up");
    check(system("wifi connect 1 < /dev/null") != 0 && wifi(WIFI_SCAN, 0, 0) < 0,
          "no second connection, no search while connected");
    // La borne change la clé de groupe : le processus resté en arrière-plan répond,
    // et donne la nouvelle clé à la carte
    static uint8_t frame[WPA_FRAME_MAX], got[WIFI_KEY_MESSAGE_MAX];
    uint8_t gtk2[16];
    for (int i = 0; i < 16; i++)
        gtk2[i] = (uint8_t)(0xB0 + i);
    size_t size = ap_message(frame, MESSAGE_G, 3, 0, gtk2, 1);
    wifi(WIFI_TEST_GIVE, (long)size, frame);
    int n = take(got, 3000);
    check(n >= AT_DATA && ap_accepts(got, (size_t)n, REPLY_G, 3), "group key change answered");
    for (int i = 0; i < 100; i++) {
        if (wifi(WIFI_TEST_KEYS, 0, &keys) == 0 && !memcmp(keys.group, gtk2, 16))
            break;
        usleep(20000);
    }
    check(!memcmp(keys.group, gtk2, 16) && keys.group_index == 1
          && !memcmp(keys.pairwise, ap_keys.tk, 16), "the new group key given to the card");
    check(system("wifi disconnect") == 0 && wifi(WIFI_GET, 0, &info) == 1 && !info.associated
          && wlan0_shows(" down 0.0.0.0/0 "), "wifi disconnect, wlan0 is down");
    // Une seconde fois : la clé retenue suffit, sans mot de passe
    memset(&keys, 0, sizeof(keys));
    check(with_access_point("wifi connect denyx-box < /dev/null", psk, list[0].bssid, info.mac,
                            gtk, &exchanged, 0) == 0 && exchanged,
          "wifi connect with the kept key");
    check(wifi(WIFI_TEST_KEYS, 0, &keys) == 0 && !memcmp(keys.pairwise, ap_keys.tk, 16),
          "the keys of the second time");
    check(system("wifi disconnect") == 0, "wifi disconnect again");
    // Comme au démarrage : wifi auto se connecte au réseau retenu, et reste là
    check(with_access_point("wifi auto < /dev/null", psk, list[0].bssid, info.mac, gtk,
                            &exchanged, 1) == 0 && exchanged, "wifi auto");
    check(wifi(WIFI_GET, 0, &info) == 1 && !info.associated, "wifi auto ends when we leave");
    // Un mauvais mot de passe : la borne se tait, la commande échoue et ne retient rien
    check(system("wifi forget") == 0 && system("wifi auto") == 0, "wifi forget, wifi auto idle");
    check(with_access_point("echo wrong-password | wifi connect 1", psk, list[0].bssid, info.mac,
                            gtk, &exchanged, 0) == 1 && !exchanged,
          "wifi connect, wrong password");
    check(stat("/etc/wifi.conf", &saved) < 0 && wifi(WIFI_GET, 0, &info) == 1 && !info.associated,
          "nothing kept after a wrong password");

    if (failures)
        printf("wifi command test FAILED (%d)\n", failures);
    else
        printf("wifi command test passed\n");
    return failures != 0;
}
