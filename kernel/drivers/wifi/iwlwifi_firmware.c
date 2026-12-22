// kernel/drivers/wifi/iwlwifi_firmware.c : lire le fichier du microcode
//
// Le fichier .ucode est une suite de boîtes étiquetées, dites « TLV » (type,
// longueur, valeur) :
//
//   en-tête   0, la marque « IWL\n », un texte de 64 octets, la version
//   puis      type (4 octets), longueur (4 octets), contenu, complété à un
//             multiple de 4 octets ; et ainsi de suite jusqu'à la fin
//
// On ne garde que quelques types. Un programme qui rencontre un type inconnu
// saute simplement sa longueur : c'est ce qui permet à Intel d'en ajouter.
//
// Les morceaux de microcode (type 19) se suivent en trois parties, séparées par
// deux morceaux spéciaux dont l'adresse sert de marque :
//
//   LMAC ... | 0xFFFFCCCC | UMAC ... | 0xAAAABBBB | PAGING ...
//
// La forme du fichier vient du pilote d'Intel pour Linux (fw/file.h, iwl-drv.c) :
// voir la mention dans iwlwifi_hardware.h.
#include "drivers/wifi/iwlwifi_firmware.h"
#include "lib/memory.h"

#define MAGIC               0x0A4C5749u     // « IWL\n »
#define HEADER_SIZE         88
#define TLV_SECTION         19              // un morceau de microcode
#define TLV_FW_VERSION      36
#define TLV_LOADER          52              // le chargeur d'image
#define SEPARATOR_CPUS      0xFFFFCCCCu
#define SEPARATOR_PAGING    0xAAAABBBBu

// Le fichier n'est pas forcément aligné : on lit octet par octet
static uint32_t read32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

const char *firmware_parse(struct firmware *f, const uint8_t *file, uint64_t size)
{
    f->major = f->minor = 0;
    f->loader = 0;
    f->loader_size = 0;
    for (int i = 0; i < FIRMWARE_PARTS; i++)
        f->counts[i] = 0;

    if (size < HEADER_SIZE || read32(file) != 0 || read32(file + 4) != MAGIC)
        return "not a firmware file";
    memcpy(f->description, file + 8, 64);
    f->description[64] = 0;

    int part = 0;
    for (uint64_t at = HEADER_SIZE; at < size;) {
        if (size - at < 8)
            return "firmware file cut in a header";
        uint32_t type = read32(file + at), length = read32(file + at + 4);
        const uint8_t *data = file + at + 8;
        if (length > size - at - 8)
            return "firmware file cut in a block";
        // Le dernier bloc peut ne pas être complété
        at += 8 + (((uint64_t)length + 3) & ~3ull);

        if (type == TLV_FW_VERSION && length >= 8) {
            f->major = read32(data);
            f->minor = read32(data + 4);
        } else if (type == TLV_LOADER) {
            f->loader = data;
            f->loader_size = length;
        } else if (type == TLV_SECTION) {
            if (length < 4)
                return "firmware section without address";
            uint32_t offset = read32(data);
            if (offset == SEPARATOR_CPUS || offset == SEPARATOR_PAGING) {
                if (++part == FIRMWARE_PARTS)
                    return "too many parts in the firmware";
                continue;
            }
            if (f->counts[part] == FIRMWARE_PART_SECTIONS)
                return "too many sections in the firmware";
            if (length == 4)
                return "empty firmware section";
            f->sections[part][f->counts[part]++] = (struct firmware_section){
                .offset = offset, .size = length - 4, .data = data + 4,
            };
        }
    }
    if (!f->counts[FIRMWARE_LMAC] || !f->counts[FIRMWARE_UMAC])
        return "no code in the firmware file";
    if (!f->loader_size)
        return "no image loader in the firmware file";
    return 0;
}

// Ce qui suit a besoin du noyau. Un petit programme d'essai compile ce fichier
// sous Linux avec -DFIRMWARE_PARSER_ONLY pour vérifier l'analyse sur un vrai fichier.
#ifndef FIRMWARE_PARSER_ONLY
#include "fs/vfs.h"
#include "mm/pmm.h"
#include "mm/vmm.h"

#define MAX_FILE_SIZE   (16ull << 20)       // les vrais font 2 Mo

const char *firmware_read(struct firmware *f, const char *path)
{
    struct node *n;
    f->file = 0;
    int error = vfs_find(path, &n);
    if (error)
        return error_text(error);
    const char *problem = 0;
    if (n->type != NODE_FILE || !n->operations->read)
        problem = "not a file";
    else if (n->size < HEADER_SIZE || n->size > MAX_FILE_SIZE)
        problem = "unexpected file size";
    if (!problem) {
        f->size = n->size;
        f->pages = (f->size + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t memory = pmm_alloc(f->pages);
        if (!memory)
            problem = "out of memory";
        else
            f->file = phys_to_virt(memory);
    }
    for (uint64_t done = 0; !problem && done < f->size;) {
        int64_t got = n->operations->read(n, f->file + done, done, f->size - done);
        if (got < 0)
            problem = error_text((int)got);
        else if (got == 0)
            problem = "file shorter than announced";
        else
            done += (uint64_t)got;
    }
    node_put(n);
    if (!problem)
        problem = firmware_parse(f, f->file, f->size);
    if (problem)
        firmware_free(f);
    return problem;
}

void firmware_free(struct firmware *f)
{
    if (f->file)
        pmm_free(virt_to_phys(f->file), f->pages);
    f->file = 0;
}
#endif
