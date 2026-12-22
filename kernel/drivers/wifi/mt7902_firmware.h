// kernel/drivers/wifi/mt7902_firmware.h : les deux fichiers du firmware de la MT7902
//
// Comme la carte Intel (voir iwlwifi_firmware.h), la MT7902 est un petit ordinateur
// dont le programme n'est pas gravé dedans. Ici il tient en deux fichiers, que
// MediaTek publie sans leurs sources et qu'on transmet tels quels :
//
//   le correctif (« patch »)   WIFI_MT7902_patch_mcu_1_1_hdr.bin
//       corrige le programme en ROM de la carte. À charger en premier.
//   le firmware (« RAM code »)  WIFI_RAM_CODE_MT7902_1.bin
//       le vrai programme : c'est lui qui sait chercher les réseaux et émettre.
//
// Chacun est fait de « régions » : un morceau de programme, et l'adresse où il doit
// aller dans la mémoire de la carte.
#ifndef MT7902_FIRMWARE_H
#define MT7902_FIRMWARE_H

#include <stdint.h>

#define MT7902_FIRMWARE_FOLDER  "/lib/firmware/mediatek/"
#define MT7902_PATCH_FILE       "WIFI_MT7902_patch_mcu_1_1_hdr.bin"
#define MT7902_RAM_FILE         "WIFI_RAM_CODE_MT7902_1.bin"
#define MT7902_MAX_REGIONS      32          // les vrais fichiers en ont moins de 10

struct mt7902_region {
    uint32_t address;                   // où elle va dans la mémoire de la carte
    uint32_t size;
    uint32_t mode;                      // chiffrée ou non, avec quelle clé : le mot
                                        //   « mode » de la commande qui l'annonce
    int skip;                           // présente dans le fichier, mais pas à charger
    const uint8_t *data;
};

struct mt7902_image {
    uint64_t size;                      // taille du fichier
    char version[17];                   // texte lisible : version ou plate-forme
    char build[17];                     // date de fabrication, en texte
    uint32_t hw_sw_version;             // correctif seulement
    struct mt7902_region regions[MT7902_MAX_REGIONS];
    int count;
    // Firmware seulement : l'adresse où le démarrer, si le fichier en impose une
    int start_override;
    uint32_t start_address;
};

// Retrouvent les régions dans un fichier déjà en mémoire. Les pointeurs de `image`
// désignent l'intérieur de `file`. Renvoient 0, ou ce qui ne va pas (en anglais).
const char *mt7902_patch_parse(struct mt7902_image *image, const uint8_t *file, uint64_t size);
const char *mt7902_ram_parse(struct mt7902_image *image, const uint8_t *file, uint64_t size);

// La somme de tous les octets à charger, pour make test-mt7902-firmware
uint64_t mt7902_image_sum(const struct mt7902_image *image, uint64_t *bytes);

#endif
