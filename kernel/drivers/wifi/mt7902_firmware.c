// kernel/drivers/wifi/mt7902_firmware.c : lire les deux fichiers du firmware
//
// Les deux fichiers n'ont pas la même forme.
//
// Le correctif commence par un sommaire, en gros-boutiste (octet fort d'abord, à
// l'inverse du PC) :
//
//   0    date de fabrication (16 caractères), plate-forme (4 caractères)
//   20   version matériel/logiciel, version du correctif, somme de contrôle
//   32   description : ..., nombre de régions (à 44), ...
//   96   une fiche de 64 octets par région : type, position dans le fichier,
//        taille, puis adresse dans la carte, longueur, clé de chiffrement
//   ...  le contenu des régions
//
// Le firmware a son sommaire à la FIN, en petit-boutiste :
//
//   0    le contenu des régions, bout à bout
//   ...  une fiche de 40 octets par région : ..., adresse (à 16), longueur (à 20),
//        options (à 24)
//   fin  les 36 derniers octets : puce, nombre de régions (à 2), version
//        (10 caractères à 7), date (15 caractères à 17), somme de contrôle
//
// Le contenu est chiffré et signé par MediaTek : on ne peut pas le lire, seulement
// le transmettre. Les options disent à la carte avec quelle clé le déchiffrer.
//
// La forme des fichiers vient du pilote de MediaTek pour Linux (mt76_connac_mcu.h,
// mt76_connac_mcu.c) : voir la mention dans mt7902_hardware.h.
#include "drivers/wifi/mt7902_firmware.h"
#include "drivers/wifi/mt7902_hardware.h"
#include "lib/memory.h"

#define PATCH_HEADER_SIZE   96
#define PATCH_COUNT_AT      44
#define PATCH_SECTION_SIZE  64
#define PATCH_TYPE_MASK     0xFFFFu
#define PATCH_TYPE_INFO     2
#define PATCH_KEY_NOT_SUPPORTED 0xFFFFFFFFu
#define PATCH_ENC_PLAIN     0
#define PATCH_ENC_AES       1
#define PATCH_ENC_SCRAMBLE  2

#define RAM_TRAILER_SIZE    36
#define RAM_REGION_SIZE     40
#define FEATURE_ENCRYPT     (1u << 0)
#define FEATURE_KEY_INDEX(f) ((f) >> 1 & 3)
#define FEATURE_ENCRY_MODE  (1u << 4)
#define FEATURE_OVERRIDE_ADDRESS (1u << 5)  // le firmware démarre à l'adresse de cette région
#define FEATURE_NOT_DOWNLOADED (1u << 6)

// Les fichiers ne sont pas forcément alignés : on lit octet par octet
static uint32_t big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t little32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// Copie un texte de taille fixe, sans zéro final dans le fichier, et remplace ce
// qui ne s'affiche pas. La date du correctif finit par un saut de ligne dans le
// fichier : on s'arrête dessus comme sur un zéro.
static void copy_text(char *to, const uint8_t *from, int length)
{
    int end = 0;
    for (int i = 0; i < length; i++) {
        if (!from[i] || from[i] == '\n')
            break;
        to[i] = from[i] >= 0x20 && from[i] < 0x7F ? (char)from[i] : '?';
        end = i + 1;
    }
    while (end > 0 && to[end - 1] == ' ')
        end--;
    to[end] = 0;
}

static void clear(struct mt7902_image *image, uint64_t size)
{
    image->size = size;
    image->version[0] = image->build[0] = 0;
    image->hw_sw_version = 0;
    image->count = 0;
    image->start_override = 0;
    image->start_address = 0;
}

const char *mt7902_patch_parse(struct mt7902_image *image, const uint8_t *file, uint64_t size)
{
    clear(image, size);
    if (size < PATCH_HEADER_SIZE)
        return "patch file too short";
    copy_text(image->build, file, 16);
    copy_text(image->version, file + 16, 4);
    image->hw_sw_version = big32(file + 20);

    uint32_t count = big32(file + PATCH_COUNT_AT);
    if (count == 0 || count > MT7902_MAX_REGIONS)
        return "unexpected number of regions in the patch file";
    if (size < PATCH_HEADER_SIZE + (uint64_t)count * PATCH_SECTION_SIZE)
        return "patch file cut in its header";

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *s = file + PATCH_HEADER_SIZE + i * PATCH_SECTION_SIZE;
        if ((big32(s) & PATCH_TYPE_MASK) != PATCH_TYPE_INFO)
            return "unknown kind of region in the patch file";
        uint32_t at = big32(s + 4), length = big32(s + 16), key = big32(s + 20);
        if (at > size || length > size - at)
            return "patch file cut in a region";

        uint32_t mode = DL_MODE_NEED_RSP;
        if (key != PATCH_KEY_NOT_SUPPORTED)
            switch (key >> 24) {
            case PATCH_ENC_PLAIN:
                break;
            case PATCH_ENC_AES:
                mode |= DL_MODE_ENCRYPT | DL_MODE_KEY_INDEX(key) | DL_MODE_RESET_SEC_IV;
                break;
            case PATCH_ENC_SCRAMBLE:
                mode |= DL_MODE_ENCRYPT | DL_MODE_ENCRY_MODE_SEL | DL_MODE_RESET_SEC_IV;
                break;
            default:
                return "unknown encryption in the patch file";
            }
        image->regions[image->count++] = (struct mt7902_region){
            .address = big32(s + 12), .size = length, .mode = mode, .data = file + at,
        };
    }
    return 0;
}

const char *mt7902_ram_parse(struct mt7902_image *image, const uint8_t *file, uint64_t size)
{
    clear(image, size);
    if (size < RAM_TRAILER_SIZE)
        return "firmware file too short";
    const uint8_t *trailer = file + size - RAM_TRAILER_SIZE;
    uint32_t count = trailer[2];
    copy_text(image->version, trailer + 7, 10);
    copy_text(image->build, trailer + 17, 15);
    if (count == 0 || count > MT7902_MAX_REGIONS)
        return "unexpected number of regions in the firmware file";
    uint64_t table = (uint64_t)count * RAM_REGION_SIZE;
    if (size < RAM_TRAILER_SIZE + table)
        return "firmware file cut in its trailer";
    uint64_t content = size - RAM_TRAILER_SIZE - table;     // ce qui précède les fiches

    uint64_t at = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *r = trailer - table + i * RAM_REGION_SIZE;
        uint32_t address = little32(r + 16), length = little32(r + 20);
        uint8_t feature = r[24];
        if (length > content - at)
            return "firmware file cut in a region";

        uint32_t mode = DL_MODE_NEED_RSP | DL_MODE_KEY_INDEX(FEATURE_KEY_INDEX(feature));
        if (feature & FEATURE_ENCRYPT)
            mode |= DL_MODE_ENCRYPT | DL_MODE_RESET_SEC_IV;
        if (feature & FEATURE_ENCRY_MODE)
            mode |= DL_MODE_ENCRY_MODE_SEL;
        int skip = (feature & FEATURE_NOT_DOWNLOADED) != 0;
        if (!skip && feature & FEATURE_OVERRIDE_ADDRESS) {
            image->start_override = 1;
            image->start_address = address;
        }
        image->regions[image->count++] = (struct mt7902_region){
            .address = address, .size = length, .mode = mode, .skip = skip, .data = file + at,
        };
        at += length;
    }
    return 0;
}

uint64_t mt7902_image_sum(const struct mt7902_image *image, uint64_t *bytes)
{
    uint64_t sum = 0;
    *bytes = 0;
    for (int i = 0; i < image->count; i++) {
        const struct mt7902_region *r = &image->regions[i];
        if (r->skip)
            continue;
        *bytes += r->size;
        for (uint32_t k = 0; k < r->size; k++)
            sum += r->data[k];
    }
    return sum;
}
