// user/bin/login/welcome.c : l'accueil, juste après la connexion
//
// Un petit tableau de bord : la version, la date, puis le processeur, la mémoire, la
// partition système, le réseau et depuis quand denyx tourne. Tout vient de /proc et
// des appels du système, relus à chaque connexion :
//   /proc/cpuinfo   le nom du processeur, et une entrée par processeur
//   /proc/meminfo   la mémoire libre et totale, en Ko
//   /proc/uptime    les secondes depuis le démarrage
//   disk_info("/")  la partition système, sa taille et sa place libre
//   network()       chaque carte réseau, son adresse et sa passerelle
// Ensuite vient /etc/motd, le message de l'administrateur, s'il en a écrit un.
#include <arpa/inet.h>
#include <time.h>
#include <denyx/network.h>
#include <denyx/version.h>
#include "login.h"

#define LINE 78                         // la largeur du tableau

#define NORMAL "\033[0m"
#define BOLD   "\033[1m"
#define GRAY   "\033[90m"
#define GREEN  "\033[92m"
#define YELLOW "\033[93m"
#define RED    "\033[91m"
#define CYAN   "\033[96m"
#define WHITE  "\033[97m"

// Le contenu d'un petit fichier de /proc, ou un texte vide
static void read_text(const char *path, char *text, size_t size)
{
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, text, size - 1);
    if (fd >= 0)
        close(fd);
    text[n > 0 ? n : 0] = 0;
}

// La valeur après « nom » dans un texte de /proc : « MemFree:  1234 kB »
static const char *value_after(const char *text, const char *name)
{
    const char *p = strstr(text, name);
    if (!p)
        return 0;
    p += strlen(name);
    while (*p == ' ' || *p == ':' || *p == '\t')
        p++;
    return p;
}

static void rule(void)
{
    printf("  " GRAY);
    for (int i = 0; i < LINE - 4; i++)
        printf("─");
    printf(NORMAL "\n");
}

static void label(const char *name)
{
    printf("  " CYAN "%-12s" NORMAL, name);
}

// Une barre de 20 cases, verte, puis jaune, puis rouge quand elle se remplit
static void bar(long used, long total)
{
    int percent = total > 0 ? (int)(used * 100 / total) : 0;
    int filled = (percent * 20 + 50) / 100;
    printf(" %s", percent < 70 ? GREEN : percent < 90 ? YELLOW : RED);
    for (int i = 0; i < 20; i++)
        printf("%s", i < filled ? "█" : GRAY "░");
    printf(NORMAL " %d%%", percent);
}

static void show_processor(void)
{
    static char text[8192];
    read_text("/proc/cpuinfo", text, sizeof(text));
    int count = 0;
    for (const char *p = text; (p = strstr(p, "processor")); p++)
        count++;
    char name[64] = "unknown model";
    const char *model = value_after(text, "model name");
    if (model && *model != '\n') {
        size_t length = strcspn(model, "\n");
        snprintf(name, sizeof(name), "%.*s", (int)length, model);
    }
    label("Processor");
    printf(WHITE "%s" NORMAL ", %d running\n", name, count);
}

static void show_memory(void)
{
    char text[256];
    read_text("/proc/meminfo", text, sizeof(text));
    const char *free_text = value_after(text, "MemFree"), *total_text = value_after(text, "MemTotal");
    long free_kb = free_text ? atol(free_text) : 0, total_kb = total_text ? atol(total_text) : 0;
    char used[16], total[16];
    size_text(used, sizeof(used), (uint64_t)(total_kb - free_kb) * 1024);
    size_text(total, sizeof(total), (uint64_t)total_kb * 1024);
    char line[64];
    snprintf(line, sizeof(line), "%s used of %s", used, total);
    label("Memory");
    printf("%-36s", line);              // même largeur partout : les barres s'alignent
    bar(total_kb - free_kb, total_kb);
    printf("\n");
}

static void show_disk(void)
{
    struct disk_info d;
    label("System");
    if (disk_info("/", &d) < 0) {
        printf(GRAY "unknown" NORMAL "\n");
        return;
    }
    char free_text[16], total[16];
    size_text(free_text, sizeof(free_text), d.free);
    size_text(total, sizeof(total), d.total);
    char line[96];
    snprintf(line, sizeof(line), "%s, %s free of %s", d.device, free_text, total);
    printf("%-36s", line);
    bar((long)((d.total - d.free) / 1024), (long)(d.total / 1024));
    printf("\n");
}


// Une carte Wi-Fi sans réseau : elle est peut-être en train de se connecter
// (wifi auto, au démarrage), ce qui prend quelques secondes
static void show_wifi(const struct wifi_info *card)
{
    if (card->associated)
        printf(YELLOW "connecting to %s..." NORMAL "\n", card->network.ssid);
    else if (card->activity == WIFI_JOINING)
        printf(YELLOW "connecting..." NORMAL "\n");
    else if (card->activity == WIFI_SEARCHING)
        printf(YELLOW "searching for networks..." NORMAL "\n");
    else
        printf(GRAY "Wi-Fi, not connected" NORMAL " (wifi scan, sudo wifi connect)\n");
}

static void show_network(void)
{
    struct interface_info info;
    int shown = 0;
    for (long i = 1; network(NETWORK_GET, i, &info) == 1; i++) {
        if (!strcmp(info.name, "lo"))
            continue;
        label(shown++ ? "" : "Network");
        printf(WHITE "%-8s" NORMAL, info.name);
        // Les adresses de struct interface_info sont dans l'ordre du réseau, comme
        // s_addr : inet_ntoa les écrit telles quelles
        struct in_addr a = { info.address };
        struct wifi_info card;
        if (!info.link && !strncmp(info.name, "wlan", 4) && wifi(WIFI_GET, 0, &card) == 1)
            show_wifi(&card);
        else if (!info.link)
            printf(GRAY "no cable or no link" NORMAL "\n");
        else if (!info.address)
            printf(YELLOW "waiting for an address" NORMAL "\n");
        else {
            // 255.255.255.0 : 24 bits à 1, « /24 »
            int prefix = 0;
            for (uint32_t m = info.netmask; m; m &= m - 1)
                prefix++;
            printf(GREEN "%s/%d" NORMAL, inet_ntoa(a), prefix);
            if (info.gateway) {
                struct in_addr g = { info.gateway };
                printf(", gateway %s", inet_ntoa(g));
            }
            printf(GRAY " (%s%s)" NORMAL "\n", info.driver, info.dhcp ? ", DHCP" : "");
        }
    }
    if (!shown) {
        label("Network");
        printf(GRAY "no network card" NORMAL "\n");
    }
}

static void show_uptime(void)
{
    char text[32];
    read_text("/proc/uptime", text, sizeof(text));
    long seconds = atol(text);
    label("Up for");
    if (seconds >= 86400)
        printf("%ld d %ld h\n", seconds / 86400, seconds % 86400 / 3600);
    else if (seconds >= 3600)
        printf("%ld h %02ld min\n", seconds / 3600, seconds % 3600 / 60);
    else if (seconds >= 60)
        printf("%ld min %02ld s\n", seconds / 60, seconds % 60);
    else
        printf("%ld s\n", seconds);
}

void welcome(const struct user *u)
{
    // En haut : la version à gauche, la date à droite
    char date[64];
    time_t now = time(0);
    strftime(date, sizeof(date), "%A %e %B %Y, %H:%M", localtime(&now));
    char title[32];
    int width = snprintf(title, sizeof(title), "denyx %s", DENYX_VERSION);
    printf("\n  " BOLD CYAN "denyx" NORMAL " " WHITE "%s" NORMAL "%*s" GRAY "%s" NORMAL "\n",
           DENYX_VERSION, LINE - 4 - width - (int)strlen(date), "", date);
    rule();
    show_processor();
    show_memory();
    show_disk();
    show_network();
    show_uptime();
    rule();
    printf("  Hello " BOLD WHITE "%s" NORMAL ". This is console %d (Alt+F1 to Alt+F6).\n"
           "  Type " BOLD "help" NORMAL " for the list of commands.\n\n", u->name, use_console(0));
}
