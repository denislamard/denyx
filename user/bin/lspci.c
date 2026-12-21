// lspci : les périphériques PCI du PC, dont la carte réseau
//   -n   sans les noms : seulement les numéros
//
// Le noyau donne dans /proc/pci l'adresse, l'identifiant (fabricant:modèle) et la classe
// de chacun. La classe dit à quoi il sert. Le nom vient des tables d'ici : elles ont
// surtout les cartes réseau courantes, avec le pilote que Linux utilise pour elles.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

#define NETWORK_COLOR "\033[1;33m"      // gras, jaune

static const struct { unsigned class; const char *name; } classes[] = {
    { 0x0101, "IDE disk" },       { 0x0104, "RAID disks" },      { 0x0106, "SATA disks" },
    { 0x0108, "NVMe disk" },      { 0x0200, "Ethernet" },        { 0x0280, "Wi-Fi" },
    { 0x0300, "graphics" },       { 0x0302, "graphics" },        { 0x0380, "graphics" },
    { 0x0401, "audio" },          { 0x0403, "audio" },           { 0x0480, "multimedia" },
    { 0x0500, "memory" },         { 0x0580, "memory" },          { 0x0600, "host bridge" },
    { 0x0601, "ISA bridge" },     { 0x0604, "PCI bridge" },      { 0x0680, "bridge" },
    { 0x0700, "serial port" },    { 0x0780, "communication" },   { 0x0805, "SD card reader" },
    { 0x0880, "system" },         { 0x0C03, "USB" },             { 0x0C05, "SMBus" },
    { 0x0C80, "serial bus" },     { 0x1080, "encryption" },      { 0x1180, "signal processing" },
    { 0x1200, "accelerator" },    { 0xFF00, "card reader" },
};

static const struct { unsigned vendor; const char *name; } vendors[] = {
    { 0x1002, "AMD" },      { 0x1022, "AMD" },        { 0x10DE, "NVIDIA" },   { 0x10EC, "Realtek" },
    { 0x1217, "O2 Micro" }, { 0x1234, "QEMU" },       { 0x144D, "Samsung" },  { 0x14C3, "MediaTek" },
    { 0x14E4, "Broadcom" }, { 0x15B7, "SanDisk" },    { 0x168C, "Qualcomm" }, { 0x17CB, "Qualcomm" },
    { 0x1969, "Qualcomm" }, { 0x1AF4, "virtio" },     { 0x1B36, "QEMU" },     { 0x1C5C, "SK hynix" },
    { 0x1D6A, "Aquantia" }, { 0x1E0F, "Kioxia" },     { 0x2646, "Kingston" }, { 0x8086, "Intel" },
    { 0xC0A9, "Crucial" },
};

// Les modèles d'une même famille partagent un pilote. Tirés de la liste pci.ids.
static const struct { unsigned vendor; const char *name, *driver; unsigned short devices[40]; } cards[] = {
    { 0x8086, "82540EM", "e1000", { 0x100A, 0x100E, 0x1015 } },
    { 0x8086, "82574L", "e1000e", { 0x10D3, 0x10F6 } },
    { 0x8086, "82576", "igb", { 0x10C9, 0x10E6, 0x10E7, 0x10E8, 0x150A, 0x1526 } },
    { 0x8086, "I210", "igb", { 0x1533, 0x1536, 0x1537, 0x1538, 0x157B, 0x157C, 0x15F6 } },
    { 0x8086, "I211", "igb", { 0x1539 } },
    { 0x8086, "I217", "e1000e", { 0x153A, 0x153B } },
    { 0x8086, "I218", "e1000e", { 0x1559, 0x155A, 0x15A0, 0x15A1, 0x15A2, 0x15A3 } },
    { 0x8086, "I219", "e1000e", {
        0x0D4C, 0x0D4D, 0x0D4E, 0x0D4F, 0x0D53, 0x0D55, 0x0DC5, 0x0DC6, 0x156F, 0x1570, 0x15B7,
        0x15B8, 0x15B9, 0x15BB, 0x15BC, 0x15BD, 0x15BE, 0x15D6, 0x15D7, 0x15D8, 0x15DF, 0x15E0,
        0x15E1, 0x15E2, 0x15E3, 0x15F4, 0x15F5, 0x15F9, 0x15FA, 0x15FB, 0x15FC, 0x1A1C, 0x1A1D,
        0x1A1E, 0x1A1F } },
    { 0x8086, "I225", "igc", { 0x0D9F, 0x15F2, 0x15F3, 0x5502 } },
    { 0x8086, "I226", "igc", { 0x125B, 0x125C, 0x125D } },
    { 0x8086, "Wireless-AC", "iwlwifi", { 0x24FB, 0x2526, 0x3166, 0x9DF0 } },
    { 0x8086, "AX200", "iwlwifi", { 0x2723 } },
    { 0x8086, "AX201", "iwlwifi", { 0xA0F0 } },
    { 0x8086, "AX210", "iwlwifi", { 0x2725 } },
    { 0x8086, "BE200", "iwlwifi", { 0x272B } },
    { 0x10EC, "RTL8139", "8139too", { 0x8139 } },
    { 0x10EC, "RTL810x", "r8169", { 0x8136 } },
    { 0x10EC, "RTL8111/8168", "r8169", { 0x8161, 0x8168 } },
    { 0x10EC, "RTL8169", "r8169", { 0x8167, 0x8169 } },
    { 0x10EC, "RTL8125", "r8169", { 0x8125 } },
    { 0x10EC, "RTL8821CE", "rtw88", { 0xC821 } },
    { 0x10EC, "RTL8822CE", "rtw88", { 0xC822, 0xC82F } },
    { 0x10EC, "RTL8852AE", "rtw89", { 0x8852, 0xA85A } },
    { 0x10EC, "RTL8852BE", "rtw89", { 0xB852, 0xB85B } },
    { 0x10EC, "RTL8852CE", "rtw89", { 0xC852 } },
    { 0x14C3, "MT7921", "mt7921e", { 0x0608, 0x7961 } },
    { 0x14C3, "MT7922", "mt7921e", { 0x0616, 0x7922 } },
    { 0x17CB, "QCNFA765", "ath11k", { 0x1103 } },
    { 0x17CB, "WCN785x", "ath12k", { 0x1107 } },
    { 0x168C, "QCA6174", "ath10k", { 0x003E } },
    { 0x168C, "QCA9377", "ath10k", { 0x0042 } },
    { 0x1969, "AR8161/8171", "alx", { 0x1090, 0x1091, 0x10A0, 0x10A1 } },
    { 0x1969, "Killer E2x00", "alx", { 0xE091, 0xE0A1, 0xE0B1 } },
    { 0x1D6A, "AQC107", "atlantic", { 0x0001, 0x07B1, 0x87B1, 0xD107 } },
    { 0x1D6A, "AQC108", "atlantic", { 0x08B1, 0xD108 } },
    { 0x1D6A, "AQC113", "atlantic", { 0x04C0, 0x14C0, 0x94C0 } },
    { 0x1AF4, "network", "virtio_net", { 0x1000, 0x1041 } },
};

#define COUNT(table) (sizeof(table) / sizeof((table)[0]))

// Lit un nombre en hexadécimal, et passe le caractère qui le suit
static unsigned read_hex(const char **s)
{
    unsigned n = 0;
    for (;; (*s)++) {
        char c = **s;
        if (c >= '0' && c <= '9')
            n = n * 16 + (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            n = n * 16 + (unsigned)(c - 'a' + 10);
        else
            break;
    }
    if (**s)
        (*s)++;
    return n;
}

static void show_names(unsigned vendor, unsigned device, unsigned class, int use_colors)
{
    const char *kind = "other";
    int network = class >> 8 == 2;
    for (size_t i = 0; i < COUNT(classes); i++)
        if (classes[i].class == class)
            kind = classes[i].name;
    int colored = network && use_colors;
    printf("  %s%-18s", colored ? NETWORK_COLOR : "", network && class != 0x0200 && class != 0x0280
                                                    ? "network" : kind);
    for (size_t i = 0; i < COUNT(vendors); i++)
        if (vendors[i].vendor == vendor)
            printf(" %s", vendors[i].name);
    for (size_t i = 0; network && i < COUNT(cards); i++)
        for (size_t j = 0; j < COUNT(cards[i].devices) && cards[i].devices[j]; j++)
            if (cards[i].vendor == vendor && cards[i].devices[j] == device)
                printf(" %s (Linux driver: %s)", cards[i].name, cards[i].driver);
    printf("%s", colored ? "\033[0m" : "");
}

int main(int argc, char **argv)
{
    char *line = 0;
    size_t room = 0;
    int option, names = 1, columns, rows, use_colors = console_size(1, &columns, &rows) == 0;
    while ((option = getopt(argc, argv, "n")) != -1)
        if (option == 'n')
            names = 0;
        else
            argc = -1;
    if (optind != argc) {
        fprintf(stderr, "usage: lspci [-n]\n");
        return 2;
    }
    FILE *f = fopen("/proc/pci", "r");
    if (!f)
        return complain("lspci", "/proc/pci", errno);
    while (getline(&line, &room, f) > 0) {      // 85:00.0 8086:125c 020000
        line[strcspn(line, "\n")] = 0;
        const char *s = line;
        while (*s && *s != ' ')
            s++;
        s += *s == ' ';
        unsigned vendor = read_hex(&s), device = read_hex(&s), class = read_hex(&s) >> 8;
        printf("%s", line);
        if (names)
            show_names(vendor, device, class, use_colors);
        printf("\n");
    }
    free(line);
    fclose(f);
    return 0;
}
