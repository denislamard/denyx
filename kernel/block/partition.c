// kernel/block/partition.c : le découpage d'un disque
//
// Deux formats. GPT, celui de l'UEFI : un en-tête dans le bloc 1, puis une liste
// de partitions, le tout protégé par des empreintes CRC32. MBR, l'ancien : quatre
// partitions décrites à la fin du bloc 0. Un disque GPT garde un MBR qui ne
// décrit qu'une fausse partition, de type 0xEE, pour les vieux outils.
//
// Le disque peut contenir n'importe quoi : on vérifie tout avant de s'en servir.
#include "block/partition.h"
#include "lib/crc32.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"

struct gpt_header {
    char signature[8];
    uint32_t revision, header_size, header_crc, reserved;
    uint64_t here, copy, first_usable, last_usable;
    uint8_t disk_id[16];
    uint64_t entries;               // premier bloc de la liste
    uint32_t entry_count, entry_size, entries_crc;
} __attribute__((packed));

struct gpt_entry {
    uint8_t type[16], id[16];
    uint64_t first, last, attributes;
    uint16_t name[36];
};

struct mbr_entry {
    uint8_t status, start_chs[3], type, end_chs[3];
    uint32_t first, count;
};

#define MBR_ENTRIES 446
#define MAX_ENTRIES 128

static const char *gpt_kind(const uint8_t *type)
{
    // Les 4 premiers octets suffisent à reconnaître les types courants
    switch (*(const uint32_t *)type) {
    case 0xC12A7328: return "EFI system";
    case 0x0FC63DAF: return "Linux files";
    case 0xEBD0A0A2: return "Windows data";
    case 0x0657FD6D: return "Linux swap";
    default:         return "other";
    }
}

static int read_gpt(struct block_device *disk, uint8_t *block,
                    void (*found)(struct block_device *, int, uint64_t, uint64_t,
                                  const char *, const char *))
{
    if (block_read_bytes(disk, block, disk->block_size, disk->block_size) != disk->block_size)
        return 0;
    struct gpt_header h;
    memcpy(&h, block, sizeof(h));
    if (!memory_equal(h.signature, "EFI PART", 8))
        return 0;
    ((struct gpt_header *)block)->header_crc = 0;       // compté comme nul
    if (h.header_size < sizeof(h) || h.header_size > disk->block_size
        || crc32(0, block, h.header_size) != h.header_crc
        || h.entry_size != sizeof(struct gpt_entry) || h.entry_count > MAX_ENTRIES
        || h.entries >= disk->block_count)
        return 0;

    uint32_t size = h.entry_count * h.entry_size;
    struct gpt_entry *entries = kmalloc(size ? size : 1);
    if (!entries)
        return 0;
    int ok = block_read_bytes(disk, entries, h.entries * disk->block_size, size) == size
          && crc32(0, entries, size) == h.entries_crc;
    for (uint32_t i = 0; ok && i < h.entry_count; i++) {
        const struct gpt_entry *e = &entries[i];
        static const uint8_t unused[16];
        if (memory_equal(e->type, unused, 16) || e->first > e->last
            || e->last >= disk->block_count)
            continue;
        char label[37];
        int n = 0;
        for (; n < 36 && e->name[n]; n++)               // de l'UTF-16 : garder l'ASCII
            label[n] = e->name[n] >= ' ' && e->name[n] < 127 ? (char)e->name[n] : '?';
        label[n] = 0;
        found(disk, (int)i + 1, e->first, e->last - e->first + 1, gpt_kind(e->type), label);
    }
    kfree(entries);
    return ok;
}

void partition_scan(struct block_device *disk,
                    void (*found)(struct block_device *, int, uint64_t, uint64_t,
                                  const char *, const char *))
{
    uint8_t *block = kmalloc(disk->block_size);
    struct mbr_entry mbr[4];
    if (!block)
        return;
    if (block_read_bytes(disk, block, 0, disk->block_size) != disk->block_size
        || block[510] != 0x55 || block[511] != 0xAA) {
        kfree(block);
        return;
    }
    memcpy(mbr, block + MBR_ENTRIES, sizeof(mbr));

    // Une clé sans partitions commence par un système de fichiers, qui finit
    // aussi par 55 AA : chaque ligne doit donc avoir un sens
    int valid = 1, gpt = 0;
    for (int i = 0; i < 4; i++) {
        if (mbr[i].status & 0x7F)
            valid = 0;
        else if (mbr[i].type == 0xEE)
            gpt = 1;
        else if (mbr[i].type && (!mbr[i].first || mbr[i].first >= disk->block_count
                                 || mbr[i].count > disk->block_count - mbr[i].first))
            valid = 0;
    }
    if (valid && gpt) {
        if (!read_gpt(disk, block, found))
            kprintf("  %s: damaged partition table\n", disk->name);
    } else if (valid)
        for (int i = 0; i < 4; i++)
            if (mbr[i].type && mbr[i].count)
                found(disk, i + 1, mbr[i].first, mbr[i].count,
                      mbr[i].type == 0x83 ? "Linux files" : mbr[i].type == 0xEF ? "EFI system"
                      : "other", "");
    kfree(block);
}
