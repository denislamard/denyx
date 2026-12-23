// wifi : la carte Wi-Fi et les réseaux autour
//   wifi                 la carte ; la borne, l'adresse et les compteurs si on est connecté
//   wifi scan            chercher les réseaux et les afficher, du plus fort au plus
//                        faible, chacun avec son numéro
//   wifi connect NUMÉRO  se connecter au réseau qui porte ce numéro dans la dernière
//                        liste affichée : demande son mot de passe (root)
//   wifi connect NOM     pareil, par le nom du réseau : cherche d'abord (root)
//   wifi auto            se connecter au réseau retenu dans /etc/wifi.conf, s'il y en
//                        a un, et rester là : c'est ce que lance /etc/init.conf (root)
//   wifi disconnect      quitter la borne (root)
//   wifi forget          oublier le réseau retenu dans /etc/wifi.conf (root)
//
// Se connecter, c'est : se faire accepter par la borne (le noyau et le pilote s'en
// chargent), puis prouver qu'on connaît le mot de passe et recevoir les clés, par
// l'échange de quatre messages (user/lib/wpa). Cet échange se fait ici ; le noyau
// ne fait que porter les messages et ranger les clés dans la carte.
//
// Avec les clés, la carte devient une carte réseau comme une autre : wlan0, qui
// demande son adresse à la box (DHCP). Voir ifconfig.
//
// Une fois l'échange réussi, le réseau est retenu dans /etc/wifi.conf : son nom et
// la clé tirée du mot de passe, pas le mot de passe. La fois suivante, on ne le
// redemande pas, et wifi auto s'y connecte au démarrage.
//
// Un processus reste en arrière-plan tant qu'on est connecté (keep) : la borne
// change de temps en temps la clé des trames envoyées à tout le monde, et il faut
// lui répondre avec les clés de l'échange, que lui seul connaît.
// Voir docs/wifi-plan.md.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <denyx/network.h>

#include "../../lib/wpa/wpa.h"

#define SAVED           "/etc/wifi.conf"
#define EXCHANGE_MS     6000            // tout l'échange des clés, au plus
#define ADDRESS_S       8               // l'attente de l'adresse, au débit choisi par la carte
#define ADDRESS_SLOW_S  12              // puis au débit le plus lent
#define AUTO_TRIES      4               // wifi auto : combien de fois chercher le réseau
#define AUTO_PAUSE_S    5               // et combien attendre entre deux

// L'échange des clés avec la borne : gardé après la connexion, pour répondre quand
// elle change la clé de groupe
static struct wpa_session session;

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

// L'adresse de wlan0, lue dans /proc/network :
// « wlan0 mt7902 28:2e:... up 192.168.1.20/24 192.168.1.254 ... »
static int read_address(char address[24], char gateway[24])
{
    char line[256], name[16], driver[16], mac[24], link[8];
    int found = 0;
    FILE *file = fopen("/proc/network", "r");
    if (!file)
        return 0;
    while (!found && fgets(line, sizeof(line), file))
        found = sscanf(line, "%15s %15s %23s %7s %23s %23s", name, driver, mac, link, address,
                       gateway) == 6
                && !strcmp(name, "wlan0") && strncmp(address, "0.0.0.0/", 8);
    fclose(file);
    return found;
}

// Ce qui est passé depuis la connexion. Deux lignes courtes : elles doivent tenir
// sur une photo de l'écran.
static void print_counts(const struct wifi_info *info)
{
    printf("data frames: %u sent, %u received, %u dropped%s\n", info->data_sent,
           info->data_received, info->send_dropped, info->slow ? " (lowest rate)" : "");
    printf("card: %u reports/%u frames%s, read %u, unreadable %u, reclaimed %u\n",
           info->send_reports, info->frames_sent,
           info->send_errors & 1 ? " (some unacked)" : "", info->frames_decrypted,
           info->frames_unreadable, info->buffers_reclaimed);
}

static int show_card(void)
{
    struct wifi_info info;
    if (!card(&info))
        return 1;
    printf("%.8s  ", info.driver);
    print_mac(info.mac);
    if (info.associated)
        printf("  %s %s (channel %u)\n", info.connected ? "connected to" : "associated with",
               info.network.ssid, info.network.channel);
    else
        printf("  %s\n", info.activity == WIFI_SEARCHING ? "searching for networks"
                         : info.activity == WIFI_JOINING ? "joining a network" : "not connected");
    if (info.connected) {
        char address[24], gateway[24];
        if (read_address(address, gateway))
            printf("wlan0: address %s, gateway %s\n", address, gateway);
        else
            printf("wlan0: no address yet\n");
        print_counts(&info);
    }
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

// ── Le réseau retenu ──
// /etc/wifi.conf : deux lignes, « ssid=NOM » et « psk= » suivi de 64 chiffres
// hexadécimaux. Lisible par root seul : cette clé ouvre le réseau.

// La clé retenue pour le réseau `name`, s'il y en a une. Avec `name` vide : celle
// du réseau retenu, quel qu'il soit, et son nom dans `name` (WIFI_SSID_MAX + 1 octets).
static int read_saved(char *name, uint8_t psk[WPA_PSK_SIZE])
{
    char line[160], ssid[WIFI_SSID_MAX + 1] = "";
    int found = 0;
    FILE *file = fopen(SAVED, "r");
    if (!file)
        return 0;
    while (fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "ssid=", 5)) {
            snprintf(ssid, sizeof(ssid), "%s", line + 5);
        } else if (!strncmp(line, "psk=", 4) && strlen(line + 4) == 2 * WPA_PSK_SIZE) {
            found = ssid[0] && (!name[0] || !strcmp(ssid, name));
            for (int i = 0; found && i < WPA_PSK_SIZE; i++) {
                unsigned byte;
                found = sscanf(line + 4 + 2 * i, "%2x", &byte) == 1;
                psk[i] = (uint8_t)byte;
            }
        }
    }
    fclose(file);
    if (found)
        strcpy(name, ssid);
    return found;
}

static void save(const char *name, const uint8_t psk[WPA_PSK_SIZE])
{
    // Créé fermé aux autres dès le départ, et refermé s'il existait déjà
    int fd = open(SAVED, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    FILE *file = fd < 0 ? 0 : fdopen(fd, "w");
    if (!file) {
        fprintf(stderr, "wifi: could not keep the network in " SAVED ": %s\n", strerror(errno));
        return;
    }
    chmod(SAVED, 0600);
    fprintf(file, "# written by wifi connect; wifi forget removes it\nssid=%s\npsk=", name);
    for (int i = 0; i < WPA_PSK_SIZE; i++)
        fprintf(file, "%02x", psk[i]);
    fprintf(file, "\n");
    fclose(file);
    printf("network kept in " SAVED ": the password will not be asked again\n");
}

// ── Le mot de passe et les clés ──
// Demande le mot de passe et en tire la clé du réseau. Il s'affiche pendant la
// saisie : sur un mot de passe de box, long et sans mot connu, on veut voir ce
// qu'on tape.
static int ask_password(const char *name, uint8_t psk[WPA_PSK_SIZE])
{
    char password[128];
    printf("password of %s: ", name);
    fflush(stdout);
    if (!fgets(password, sizeof(password), stdin))
        return 0;
    password[strcspn(password, "\n")] = 0;
    size_t size = strlen(password);
    if (size < 8 || size > 63) {
        fprintf(stderr, "wifi: a WPA2 password has 8 to 63 characters\n");
        return 0;
    }
    wpa_psk(password, (const uint8_t *)name, strlen(name), psk);
    memset(password, 0, sizeof(password));
    return 1;
}

static void random_bytes(uint8_t *out, size_t size)
{
    FILE *file = fopen("/dev/urandom", "r");
    if (!file || fread(out, 1, size, file) != size) {
        fprintf(stderr, "wifi: no random numbers from /dev/urandom\n");
        exit(1);
    }
    fclose(file);
}

// Donne à la carte les clés de l'échange : celle des trames envoyées à tout le
// monde, et avec `pairwise` celle de nos trames avec la borne
static int give_keys(int pairwise)
{
    struct wifi_keys keys;
    memset(&keys, 0, sizeof(keys));
    memcpy(keys.pairwise, session.keys.tk, 16);
    memcpy(keys.group, session.gtk, 16);
    keys.set_pairwise = (uint8_t)pairwise;
    keys.set_group = 1;
    keys.group_index = (uint8_t)session.gtk_index;
    int result = wifi(WIFI_SET_KEYS, 0, &keys);
    memset(&keys, 0, sizeof(keys));
    return result;
}

// Reste là tant qu'on est connecté, pour répondre à la borne quand elle change la
// clé de groupe (toutes les heures, ou quand une machine quitte le réseau, selon
// les box) ou refait tout l'échange. Revient quand la connexion est finie.
static void keep(void)
{
    static uint8_t message[WIFI_KEY_MESSAGE_MAX], reply[WPA_FRAME_MAX];
    for (;;) {
        int size = wifi(WIFI_RECEIVE, 30000, message);
        if (size < 0 && errno == EINTR)
            continue;
        if (size < 0) {
            // ENOTCONN : quelqu'un a fait wifi disconnect. Sinon la borne nous a
            // renvoyés, ou la carte ne répond plus : le pilote a encore à ranger.
            struct wifi_info info;
            if (errno != ENOTCONN) {
                if (wifi(WIFI_GET, 0, &info) == 1)
                    fprintf(stderr, "wifi: connection lost: %s\n", info.problem);
                wifi(WIFI_DISCONNECT, 0, 0);
            }
            return;
        }
        size_t reply_size = 0;
        int action = size ? wpa_receive(&session, message, (size_t)size, reply, &reply_size)
                          : WPA_NOTHING;
        if (action == WPA_NOTHING || action == WPA_FAILED)
            continue;
        if (wifi(WIFI_SEND, (long)reply_size, reply) < 0)
            continue;
        if (action == WPA_NEW_GROUP_KEY || action == WPA_CONNECTED)
            give_keys(action == WPA_CONNECTED);
    }
}

// Attend que wlan0 ait une adresse, `seconds` au plus
static int wait_address(int seconds, char address[24], char gateway[24])
{
    for (int i = 0; i < seconds * 5; i++) {
        if (read_address(address, gateway))
            return 1;
        usleep(200000);
    }
    return 0;
}

// L'échange des quatre messages avec la borne, puis les clés données à la carte.
// Renvoie 0 si on est connecté, sinon pourquoi pas.
static const char *exchange_keys(const uint8_t psk[WPA_PSK_SIZE], const uint8_t ap[6],
                                 const uint8_t station[6])
{
    static uint8_t message[WIFI_KEY_MESSAGE_MAX], reply[WPA_FRAME_MAX];
    static char why[160];
    struct wifi_info info;
    int answered = 0;                   // combien de fois on a répondu au message 1
    wpa_start(&session, psk, ap, station, random_bytes);
    for (int waited = 0; waited < EXCHANGE_MS;) {
        int size = wifi(WIFI_RECEIVE, 500, message);
        if (size < 0) {
            if (errno != ECONNRESET || wifi(WIFI_GET, 0, &info) != 1)
                return strerror(errno);
            // Une borne qui renvoie pendant l'échange : presque toujours le mot de passe
            snprintf(why, sizeof(why), "%s%s", info.problem,
                     answered ? " (wrong password?)" : "");
            return why;
        }
        if (!size) {
            waited += 500;
            continue;
        }
        size_t reply_size = 0;
        int action = wpa_receive(&session, message, (size_t)size, reply, &reply_size);
        if (action == WPA_FAILED)
            return session.why;
        if (action == WPA_NOTHING)
            continue;                   // pas pour nous, ou un faux : on attend le bon
        if (wifi(WIFI_SEND, (long)reply_size, reply) < 0)
            return "could not send a key message";
        if (action == WPA_REPLY) {
            answered++;
            continue;
        }
        // Les quatre messages sont passés : la borne a vérifié notre mot de passe,
        // et nous le sien. Les clés vont dans la carte.
        if (session.gtk_size != 16)
            return "the access point uses a group key this card does not handle (not CCMP)";
        return give_keys(1) < 0 ? "the card refused the keys" : 0;
    }
    // La borne ne dit pas « mauvais mot de passe » : elle ignore notre réponse et
    // répète son premier message, puis se tait
    return answered ? "the access point did not accept our answer: wrong password?"
                    : "the access point sent no key message";
}

// Se connecte à la borne `n` avec la clé `psk`. `saved` : la clé vient de
// /etc/wifi.conf. `stay` : ne pas rendre la main, rester le processus qui garde la
// connexion (wifi auto). Renvoie le code de sortie de la commande.
static int connect_network(const struct wifi_network *n, const uint8_t psk[WPA_PSK_SIZE],
                           int saved, int stay)
{
    const char *name = n->ssid;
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
    wifi(WIFI_SLOW, 0, 0);
    int result = wifi(WIFI_CONNECT, 0, &request);
    if (result < 0 && errno == EISCONN) {
        fprintf(stderr, "wifi: already connected: wifi disconnect first\n");
        return 1;
    }
    if (result < 0)
        complain("join");
    if (wifi(WIFI_GET, 0, &info) != 1)
        return 1;
    if (result < 0) {
        printf("frames sent: %u, reports from the card: %u%s, heard from it: %u\n",
               info.frames_sent, info.send_reports,
               info.send_errors & 1 ? " (not all acknowledged)" : "", info.frames_heard);
        return 1;
    }
    printf("associated, as station number %u; exchanging keys...\n", info.number);

    const char *why = exchange_keys(psk, n->bssid, info.mac);
    if (why) {
        fprintf(stderr, "wifi: NOT CONNECTED: %s\n", why);
        if (wifi(WIFI_GET, 0, &info) == 1)
            fprintf(stderr, "wifi: key messages received: %u%s%s\n", info.key_messages,
                    info.problem[0] ? "; " : "", info.problem);
        if (saved)
            fprintf(stderr, "wifi: the key kept in " SAVED " may be out of date: wifi forget\n");
        wifi(WIFI_DISCONNECT, 0, 0);
        return 1;
    }
    printf("CONNECTED to %s: the password is right, the card has the keys\n", name);
    if (!saved)
        save(name, psk);

    // Quelqu'un doit rester pour répondre à la borne : un enfant, pendant que la
    // commande rend la main. Il ne garde ni le clavier ni un tube ouverts.
    fflush(stdout);
    pid_t keeper = stay ? -1 : fork();
    if (!keeper) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            if (null > 2)
                close(null);
        }
        keep();
        _exit(0);
    }
    if (!stay && keeper < 0)
        fprintf(stderr, "wifi: nobody will answer when the access point changes its keys: %s\n",
                strerror(errno));

    // wlan0 demande son adresse dès que les clés sont là. Si rien ne vient au débit
    // que la carte choisit, on essaie au plus lent : cela dit lequel des deux marche.
    char address[24], gateway[24];
    printf("asking for an address (DHCP)...\n");
    fflush(stdout);
    int got = wait_address(ADDRESS_S, address, gateway);
    if (!got && wifi(WIFI_GET, 0, &info) == 1 && info.connected) {
        print_counts(&info);
        printf("no address yet: trying again at the lowest rate...\n");
        fflush(stdout);
        wifi(WIFI_SLOW, 1, 0);
        got = wait_address(ADDRESS_SLOW_S, address, gateway);
        if (got)
            printf("it works at the lowest rate only: the network will be slow\n");
    }
    if (got) {
        printf("wlan0: address %s, gateway %s\n", address, gateway);
    } else {
        if (wifi(WIFI_GET, 0, &info) == 1)
            print_counts(&info);
        fprintf(stderr, "wifi: NO ADDRESS from the network; still connected (see wifi)\n");
    }
    if (stay) {
        fflush(stdout);
        keep();
    }
    return got ? 0 : 1;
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
    if (!(n->security & WIFI_SECURITY_WPA2)) {
        char security[32];
        fprintf(stderr, "wifi: %s is protected by %s: only WPA2 is handled\n", n->ssid,
                security_text(n->security, security, sizeof(security)));
        return 1;
    }

    // La clé du réseau : celle qu'on a retenue, sinon celle tirée du mot de passe
    uint8_t psk[WPA_PSK_SIZE];
    char name[WIFI_SSID_MAX + 1];
    snprintf(name, sizeof(name), "%s", n->ssid);
    int saved = read_saved(name, psk);
    if (saved)
        printf("using the key kept in " SAVED " (wifi forget to type the password again)\n");
    else if (!ask_password(name, psk))
        return 1;
    return connect_network(n, psk, saved, 0);
}

// wifi auto : se connecter au réseau retenu, sans rien demander. Lancé au démarrage
// par /etc/init.conf ; ce qu'il écrit va dans /run/log/wifi.
static int auto_connect(void)
{
    static struct wifi_network list[WIFI_NETWORKS_MAX];
    struct wifi_info info;
    uint8_t psk[WPA_PSK_SIZE];
    char name[WIFI_SSID_MAX + 1] = "";
    if (wifi(WIFI_GET, 0, &info) != 1) {
        printf("no Wi-Fi card\n");
        return 0;
    }
    if (!read_saved(name, psk)) {
        printf("no network kept in " SAVED ": wifi scan, then sudo wifi connect NUMBER\n");
        return 0;
    }
    // La dernière liste d'abord, si quelqu'un a déjà cherché ; sinon on cherche. La
    // box n'y est pas toujours (elle peut démarrer après nous) : on recommence alors
    // quelques fois.
    for (int try = 0; try < AUTO_TRIES; try++) {
        int count = wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list);
        if (try || count <= 0) {
            if (wifi(WIFI_SCAN, 0, 0) < 0)
                complain("search");
            count = wifi(WIFI_NETWORKS, WIFI_NETWORKS_MAX, list);
        }
        // Chaque borne de ce nom, de la plus forte à la plus faible
        for (int i = 0; i < count; i++) {
            if (strcmp(list[i].ssid, name) || list[i].band == 6
                || !(list[i].security & WIFI_SECURITY_WPA2))
                continue;
            if (!connect_network(&list[i], psk, 1, 1))
                return 0;               // connecté, puis la connexion s'est finie
            if (wifi(WIFI_GET, 0, &info) == 1 && info.associated) {
                keep();                 // connecté, mais sans adresse : on reste quand même
                return 1;
            }
        }
        printf("%s is not there yet\n", name);
        fflush(stdout);
        if (try + 1 < AUTO_TRIES)
            sleep(AUTO_PAUSE_S);
    }
    printf("giving up: sudo wifi connect %s to try again\n", name);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return show_card();
    if (argc == 2 && !strcmp(argv[1], "scan"))
        return scan();
    if (argc == 3 && !strcmp(argv[1], "connect"))
        return connect_to(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "auto"))
        return auto_connect();
    if (argc == 2 && !strcmp(argv[1], "forget")) {
        if (unlink(SAVED) < 0 && errno != ENOENT) {
            fprintf(stderr, "wifi: could not remove " SAVED ": %s\n", strerror(errno));
            return 1;
        }
        return 0;
    }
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
                    "       wifi auto              join the network kept in " SAVED " (root)\n"
                    "       wifi disconnect        leave it (root)\n"
                    "       wifi forget            forget the network kept in " SAVED " (root)\n");
    return 2;
}
