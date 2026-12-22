// kernel/drivers/wifi/firmware_file.h : charger en mémoire un fichier de /lib/firmware
//
// Le firmware d'une carte est un fichier ordinaire du disque. Le pilote le lit en
// entier avant de le découper : c'est ce que fait cette fonction, pour n'importe
// quelle carte.
#ifndef FIRMWARE_FILE_H
#define FIRMWARE_FILE_H

#include <stdint.h>

struct firmware_file {
    uint8_t *data;                      // le fichier entier, 0 s'il n'est pas chargé
    uint64_t size;                      // en octets
    uint64_t pages;                     // la mémoire prise, pour la rendre
};

// Lit le fichier `path` en entier. Renvoie 0, ou ce qui ne va pas (en anglais) :
// `file->data` vaut alors 0.
const char *firmware_file_load(struct firmware_file *file, const char *path);
// Rend la mémoire. Sans effet si rien n'est chargé.
void firmware_file_unload(struct firmware_file *file);

#endif
