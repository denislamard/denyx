// wifi : la carte Wi-Fi et les réseaux autour
//   wifi                 la carte, et la borne si on est associé
//   wifi scan            chercher les réseaux et les afficher, du plus fort au plus
//                        faible, chacun avec son numéro
//   wifi connect NUMÉRO  s'associer à la borne qui porte ce numéro dans la dernière
//                        liste affichée (root)
//   wifi connect NOM     pareil, par le nom du réseau : cherche d'abord (root)
//   wifi disconnect      la quitter (root)
//
// « connect » ne fait encore que la première moitié du chemin : la borne nous
// accepte, mais l'échange des clés WPA2 (user/lib/wpa) n'est pas encore branché.
// La commande le dit, montre ce qui est passé, et quitte la borne. Voir
// docs/wifi-plan.md.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/network.h>

#include "../../lib/wpa/wpa.h"

// « WPA2/WPA3 », « open »...
static const char *security_text(unsigned security, char *text, size_t size)
{
    static const struct {
        unsigned bit;
        const char *name;
    } names[] = {
        { WIFI_SECURITY_WEP, "WEP" },   { WIFI_SECURITY_WPA, "WPA" },
        { WIFI_SECURITY_WPA2, "WPA2" }, { WIFI_SECURITY_WPA3, "WPA3" },
        { WIFI_SECURITY_ENTERPRISE, "802.1X" }, { WIFI_SECURITY_OWE, "OWE" },
    };
    text[0] = 0;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!(security & names[i].bit))
            continue;
        if (text[0])
            strncat(text, "/", size - strlen(text) - 1);
        strncat(text, names[i].name, size - strlen(text) - 1);
    }
    return text[0] ? text : "open";
}

static const char *band_text(const struct wifi_network *n)
{
    return n->band == 2 ? "2.4 GHz" : n->band == 6 ? "6 GHz" : "5 GHz";
}

static void print_mac(const uint8_t *mac)
{
    printf("%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

// Dit pourquoi un appel a échoué : le noyau garde la raison précise
static void complain(const char *what)
{
    struct wifi_info info;
    int error = errno;
    if (error == EPERM)
        fprintf(stderr, "wifi: only root can %s (try sudo)\n", what);
    else if (wifi(WIFI_GET, 0, &info) == 1 && info.problem[0] && error == EIO)
        fprintf(stderr, "wifi: could not %s: %s\n", what, info.problem);
    else
        fprintf(stderr, "wifi: could not %s: %s\n", what, strerror(error));
}

// Renvoie 1 s'il y a une carte ; sinon le dit
static int card(struct wifi_info *info)
{
    int found = wifi(WIFI_GET, 0, info);
    if (found < 0)
        fprintf(stderr, "wifi: %s\n", strerror(errno));
    else if (!found)
        fprintf(stderr, "wifi: no Wi-Fi card (or its driver did not start)\n");
    return found == 1;
}

static int show_card(void)
{
    struct wifi_info info;
    if (!card(&info))
        return 1;
    printf("%.8s  ", info.driver);
    print_mac(info.mac);
    if (info.associated)
        printf("  associated with %s (channel %u), not connected yet\n", info.network.ssid,
               info.network.channel);
    else
        printf("  not connected\n");
    if (info.problem[0])
        printf("last problem: %s\n", info.problem);
    return 0;
}

// Cherche les réseaux. Renvoie leur nombre dans `list`, ou -1 après l'avoir dit.
static int search(struct wifi_network *list)
{
    struct wifi_info info;
    if (!card(&info))
        return -1;
    printf("listening to every channel...\n");
    if (wifi(WIFI_SCAN, 0, 0) < 0) {
        complain("search");
        return -1;
    }
    int count = wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list);
    if (count < 0)
        complain("read the list");
    return count;
}

static int scan(void)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];
    int count = search(list);
    if (count < 0)
        return 1;
    if (!count) {
        printf("no network heard\n");
        return 0;
    }
    // Le numéro sert à wifi connect : il reste valable jusqu'à la prochaine recherche
    printf(" no    signal   ch  band     security   name\n");
    for (int i = 0; i < count; i++) {
        const struct wifi_network *n = &list[i];
        char security[32];
        printf("%3d  %4d dBm  %3u  %-7s  %-9s  %s\n", i + 1, n->signal, n->channel, band_text(n),
               security_text(n->security, security, sizeof(security)),
               n->ssid[0] ? n->ssid : "(hidden)");
    }
    return 0;
}

// Le réseau numéro `number` de la dernière liste (celle que wifi scan a montrée),
// ou 0 après avoir dit pourquoi pas
static const struct wifi_network *by_number(struct wifi_network *list, long number)
{
    struct wifi_info info;
    if (!card(&info))
        return 0;
    int count = wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list);
    if (count < 0) {
        complain("read the list");
        return 0;
    }
    if (!count) {
        fprintf(stderr, "wifi: no list of networks yet: run wifi scan first\n");
        return 0;
    }
    if (number < 1 || number > count) {
        fprintf(stderr, "wifi: the last list has networks 1 to %d (see wifi scan)\n", count);
        return 0;
    }
    const struct wifi_network *n = &list[number - 1];
    if (!n->ssid[0])
        fprintf(stderr, "wifi: network %ld hides its name: not handled yet\n", number);
    else if (n->band == 6)
        fprintf(stderr, "wifi: network %ld is at 6 GHz: not handled yet\n", number);
    else
        return n;
    return 0;
}

// Le meilleur réseau de ce nom, après une recherche, ou 0 après avoir dit pourquoi pas
static const struct wifi_network *by_name(struct wifi_network *list, const char *name)
{
    int count = search(list);
    if (count < 0)
        return 0;
    // La liste va du plus fort au plus faible : la première borne de ce nom est
    // la meilleure. Le 6 GHz n'est pas encore géré par le pilote.
    for (int i = 0; i < count; i++)
        if (!strcmp(list[i].ssid, name) && list[i].band != 6)
            return &list[i];
    fprintf(stderr, "wifi: no network named %s (see wifi scan)\n", name);
    return 0;
}

static int connect_to(const char *which)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];
    if (geteuid()) {
        fprintf(stderr, "wifi: only root can connect (try sudo)\n");
        return 1;
    }
    // Rien que des chiffres : un numéro de la liste. Sinon, le nom d'un réseau.
    char *end;
    long number = strtol(which, &end, 10);
    const struct wifi_network *n = *which && !*end ? by_number(list, number)
                                                   : by_name(list, which);
    if (!n)
        return 1;
    const char *name = n->ssid;
    if (!(n->security & WIFI_SECURITY_WPA2)) {
        char security[32];
        fprintf(stderr, "wifi: %s is protected by %s: only WPA2 is handled\n", name,
                security_text(n->security, security, sizeof(security)));
        return 1;
    }
    printf("joining %s, channel %u (%s), %d dBm, access point ", name, n->channel, band_text(n),
           n->signal);
    print_mac(n->bssid);
    printf("...\n");

    struct wifi_connect request;
    struct wifi_info info;
    memset(&request, 0, sizeof(request));
    memcpy(request.bssid, n->bssid, 6);
    request.elements_size = WPA_RSN_SIZE;       // on demande WPA2 avec CCMP
    memcpy(request.elements, wpa_rsn, WPA_RSN_SIZE);
    int result = wifi(WIFI_CONNECT, 0, &request);
    if (result < 0)
        complain("join");
    if (wifi(WIFI_GET, 0, &info) != 1)
        return 1;
    printf("frames sent: %u, reports from the card: %u%s\n", info.frames_sent,
           info.send_reports, info.send_errors & 1 ? " (some frames were not acknowledged)" : "");
    printf("frames heard from the access point: %u\n", info.frames_heard);
    if (result < 0)
        return 1;
    printf("ASSOCIATED: the access point accepted us, as its station number %u\n", info.number);
    printf("key messages received from it: %u%s\n", info.key_messages,
           info.key_messages ? "" : " (it should have sent one)");
    printf("the WPA2 key exchange is the next step: leaving the access point for now\n");
    if (wifi(WIFI_DISCONNECT, 0, 0) < 0) {
        complain("leave");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return show_card();
    if (argc == 2 && !strcmp(argv[1], "scan"))
        return scan();
    if (argc == 3 && !strcmp(argv[1], "connect"))
        return connect_to(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "disconnect")) {
        if (wifi(WIFI_DISCONNECT, 0, 0) < 0) {
            complain("disconnect");
            return 1;
        }
        return 0;
    }
    fprintf(stderr, "usage: wifi                   the card\n"
                    "       wifi scan              search for networks, and number them\n"
                    "       wifi connect NUMBER    join a network of the last list (root)\n"
                    "       wifi connect NAME      join a network by its name (root)\n"
                    "       wifi disconnect        leave it (root)\n");
    return 2;
}
