// kernel/drivers/wifi/iwlwifi_firmware.h : le fichier du microcode de la carte Wi-Fi
//
// Une carte Wi-Fi Intel est un petit ordinateur : deux processeurs, de la mémoire,
// une radio. Son programme, le « microcode » (firmware), n'est pas gravé dedans :
// à chaque démarrage, le pilote le lit dans un fichier et le lui donne. Ce fichier
// vient d'Intel, sans ses sources ; on le transmet tel quel.
#ifndef IWLWIFI_FIRMWARE_H
#define IWLWIFI_FIRMWARE_H

#include <stdint.h>

#define FIRMWARE_FOLDER "/lib/firmware/"
#define FIRMWARE_PARTS  3
#define FIRMWARE_PART_SECTIONS 64       // la carte n'en accepte pas plus par partie

// Un morceau du microcode, et l'adresse où il ira dans la mémoire de la carte
struct firmware_section {
    uint32_t offset;
    uint32_t size;
    const uint8_t *data;
};

// Les trois parties, dans l'ordre du fichier
enum {
    FIRMWARE_LMAC,                      // le processeur qui pilote la radio
    FIRMWARE_UMAC,                      // celui qui gère le Wi-Fi au-dessus
    FIRMWARE_PAGING,                    // du code en réserve, que la carte vient
};                                      //   chercher dans notre mémoire au besoin

struct firmware {
    uint8_t *file;                      // le fichier entier, en mémoire
    uint64_t size, pages;
    char description[65];               // le texte lisible du début du fichier
    uint32_t major, minor;              // sa version : 101.6e695a70
    struct firmware_section sections[FIRMWARE_PARTS][FIRMWARE_PART_SECTIONS];
    int counts[FIRMWARE_PARTS];
    const uint8_t *loader;              // le chargeur d'image (« IML »), que le
    uint32_t loader_size;               //   programme en ROM de la carte exécute d'abord
};

// Retrouve les morceaux dans un fichier déjà en mémoire. Les pointeurs de `f`
// désignent l'intérieur de `file`. Renvoie 0, ou ce qui ne va pas (en anglais).
const char *firmware_parse(struct firmware *f, const uint8_t *file, uint64_t size);

// Lit le fichier `path` et l'analyse. Renvoie 0, ou ce qui ne va pas.
const char *firmware_read(struct firmware *f, const char *path);
void firmware_free(struct firmware *f);

#endif
