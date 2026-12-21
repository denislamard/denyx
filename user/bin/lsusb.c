// lsusb : ce qui est branché en USB
//
// Le noyau le donne dans /proc/usb : l'endroit, l'identifiant (fabricant:modèle), la
// classe, la vitesse, ce que denyx en fait, et le nom écrit dans le périphérique.
// L'endroit « 1-2.3 » veut dire : contrôleur 1, port 2, où un hub a notre port 3.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <denyx/system.h>
#include <denyx/text.h>

#define NETWORK_COLOR "\033[1;33m"      // gras, jaune

static const struct { const char *number, *name; } classes[] = {
    { "00", "several uses" },  { "01", "audio" },     { "02", "communication" },
    { "03", "mouse or keys" }, { "06", "camera" },    { "07", "printer" },
    { "08", "storage" },       { "09", "hub" },       { "0a", "communication" },
    { "0b", "smart card" },    { "0d", "security" },  { "0e", "video" },
    { "e0", "Bluetooth" },     { "ef", "several uses" }, { "ff", "special" },
};

// Les cartes réseau USB courantes ont la classe « special » : seul le modèle le dit
static const struct { const char *id, *name; } networks[] = {
    { "0b95:1720", "ASIX AX88172" },   { "0b95:1780", "ASIX AX88178" },
    { "0b95:1790", "ASIX AX88179" },   { "0b95:7720", "ASIX AX88772" },
    { "0b95:772a", "ASIX AX88772A" },  { "0b95:772b", "ASIX AX88772B" },
    { "0bda:8150", "Realtek RTL8150" }, { "0bda:8152", "Realtek RTL8152" },
    { "0bda:8153", "Realtek RTL8153" }, { "0bda:8156", "Realtek RTL8156" },
};

// Coupe le premier mot de la ligne, et renvoie la suite
static char *cut_word(char *s)
{
    while (*s && *s != ' ')
        s++;
    if (*s)
        *s++ = 0;
    return s;
}

int main(int argc, char **argv)
{
    char *line = 0;
    size_t room = 0;
    int columns, rows, use_colors = console_size(1, &columns, &rows) == 0;
    (void)argv;
    if (argc > 1) {
        fprintf(stderr, "usage: lsusb\n");
        return 2;
    }
    FILE *f = fopen("/proc/usb", "r");
    if (!f)
        return complain("lsusb", "/proc/usb", errno);
    while (getline(&line, &room, f) > 0) {      // 1-2.3 8087:0036 e0 12M - Bluetooth
        line[strcspn(line, "\n")] = 0;
        char *place = line, *id = cut_word(place), *class = cut_word(id);
        if (strcmp(id, "problem") == 0) {
            printf("%-10s not recognized: %s\n", place, class);
            continue;
        }
        char *speed = cut_word(class), *use = cut_word(speed), *name = cut_word(use);
        const char *kind = "other", *network = 0;
        for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++)
            if (strcmp(classes[i].number, class) == 0)
                kind = classes[i].name;
        for (size_t i = 0; i < sizeof(networks) / sizeof(networks[0]); i++)
            if (strcmp(networks[i].id, id) == 0) {
                network = networks[i].name;
                kind = "Ethernet";
            }
        int colored = network && use_colors;
        printf("%-10s %s  %5s  %s%-14s %-10s %s%s\n", place, id, speed,
               colored ? NETWORK_COLOR : "", kind, strcmp(use, "-") ? use : "not used",
               network ? network : name, colored ? "\033[0m" : "");
    }
    free(line);
    fclose(f);
    return 0;
}
