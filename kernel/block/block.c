// kernel/block/block.c : les disques, quel que soit leur pilote
#include "block/block.h"
#include "block/partition.h"
#include "fs/devfs.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "lib/units.h"
#include "mm/heap.h"
#include "sync/mutex.h"

static struct block_device *all;        // disques et partitions, dans l'ordre
static struct mutex lock;               // protège la liste

static int64_t node_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    return block_read_bytes((struct block_device *)n, buffer, offset, count);
}

static void node_release(struct node *n)
{
    struct block_device *b = (struct block_device *)n;
    if (b->disk)
        node_put(&b->disk->node);
    if (b->release)
        b->release(b);
    kfree(b);
}

static const struct node_operations operations = { .read = node_read, .release = node_release };

struct block_device *block_new(void)
{
    struct block_device *b = kmalloc(sizeof(*b));
    if (b) {
        memset(b, 0, sizeof(*b));
        b->node.operations = &operations;
        b->node.type = NODE_DEVICE;
        b->node.mode = 0600;            // le lire contournerait les droits des fichiers
        b->node.references = 1;
    }
    return b;
}

// Ce qui est aligné va droit dans le tampon de l'appelant. Le début et la fin
// d'un bloc passent par un bloc à nous.
int64_t block_read_bytes(struct block_device *b, void *buffer, uint64_t offset, uint64_t count)
{
    uint8_t *out = buffer, *block = 0;
    uint64_t size = b->node.size, done = 0;
    int error = 0;
    if (offset >= size)
        return 0;
    if (count > size - offset)
        count = size - offset;
    while (done < count && !error) {
        uint64_t at = offset + done, left = count - done;
        uint32_t skip = (uint32_t)(at % b->block_size);
        if (!skip && left >= b->block_size) {
            uint64_t blocks = left / b->block_size;
            if (blocks > 0x10000)
                blocks = 0x10000;
            error = b->read(b, at / b->block_size, (uint32_t)blocks, out + done);
            done += error ? 0 : blocks * b->block_size;
            continue;
        }
        if (!block && !(block = kmalloc(b->block_size)))
            return ERROR_NO_MEMORY;
        uint64_t n = b->block_size - skip < left ? b->block_size - skip : left;
        error = b->read(b, at / b->block_size, 1, block);
        if (!error) {
            memcpy(out + done, block + skip, n);
            done += n;
        }
    }
    kfree(block);
    return done ? (int64_t)done : error;
}

int block_write_bytes(struct block_device *b, const void *buffer, uint64_t offset,
                      uint64_t count)
{
    const uint8_t *in = buffer;
    uint8_t *block = 0;
    int error = 0;
    if (!b->write)
        return ERROR_READ_ONLY;
    if (offset > b->node.size || count > b->node.size - offset)
        return ERROR_INVALID;
    while (count > 0 && !error) {
        uint32_t skip = (uint32_t)(offset % b->block_size);
        uint64_t n = count / b->block_size * b->block_size;
        if (!skip && n) {
            if (n > 1u << 20)
                n = 1u << 20;
            error = b->write(b, offset / b->block_size, (uint32_t)(n / b->block_size), in);
        } else {                        // un morceau de bloc : le relire d'abord
            n = b->block_size - skip < count ? b->block_size - skip : count;
            if (!block && !(block = kmalloc(b->block_size)))
                return ERROR_NO_MEMORY;
            error = b->read(b, offset / b->block_size, 1, block);
            if (!error) {
                memcpy(block + skip, in, n);
                error = b->write(b, offset / b->block_size, 1, block);
            }
        }
        in += n;
        offset += n;
        count -= n;
    }
    kfree(block);
    return error;
}

int block_flush(struct block_device *b)
{
    return b->flush ? b->flush(b) : 0;
}

void block_set_write(struct block_device *disk,
                     int (*write)(struct block_device *, uint64_t, uint32_t, const void *),
                     int (*flush)(struct block_device *))
{
    disk->disk_write = write;
    disk->disk_flush = flush;
}

// ── Ajouter et retirer ──
static int partition_read(struct block_device *b, uint64_t first, uint32_t count, void *buffer)
{
    return b->disk->read(b->disk, b->start + first, count, buffer);
}

// Une erreur de calcul au-dessus ne doit jamais toucher la partition voisine
static int partition_write(struct block_device *b, uint64_t first, uint32_t count,
                           const void *buffer)
{
    if (first >= b->block_count || count > b->block_count - first)
        return ERROR_INVALID;
    return b->disk->disk_write(b->disk, b->start + first, count, buffer);
}

static int partition_flush(struct block_device *b)
{
    return b->disk->disk_flush(b->disk);
}

static int publish(struct block_device *b)
{
    b->node.size = b->block_count * b->block_size;
    int error = devfs_add(b->name, &b->node);
    if (error)
        return error;
    mutex_lock(&lock);
    struct block_device **p = &all;
    while (*p)
        p = &(*p)->next;
    *p = b;
    mutex_unlock(&lock);
    return 0;
}

static void add_partition(struct block_device *disk, int number, uint64_t start,
                          uint64_t count, const char *kind, const char *label)
{
    struct block_device *b = block_new();
    if (!b)
        return;
    format_text(b->name, sizeof(b->name), "%sp%d", disk->name, number);
    format_text(b->label, sizeof(b->label), "%s", label);
    b->kind = kind;
    b->block_size = disk->block_size;
    b->block_count = count;
    b->start = start;
    b->read = partition_read;
    b->disk = disk;
    if (disk->disk_write && disk->disk_flush && string_equal(label, ROOT_LABEL)) {
        b->write = partition_write;
        b->flush = partition_flush;
    }
    node_get(&disk->node);
    if (publish(b))
        node_put(&b->node);
}

int block_add(struct block_device *disk, const char *prefix)
{
    int error = ERROR_EXISTS;
    for (int i = 0; i < 100 && error == ERROR_EXISTS; i++) {
        format_text(disk->name, sizeof(disk->name), "%s%d", prefix, i);
        error = publish(disk);
    }
    if (!error)
        partition_scan(disk, add_partition);
    return error;
}

void block_remove(struct block_device *disk)
{
    struct block_device *removed = 0, *b;
    mutex_lock(&lock);
    for (struct block_device **p = &all; (b = *p);) {
        if (b == disk || b->disk == disk) {
            *p = b->next;
            b->next = removed;
            removed = b;
        } else
            p = &b->next;
    }
    mutex_unlock(&lock);
    while ((b = removed)) {
        removed = b->next;
        devfs_remove(b->name);
        node_put(&b->node);
    }
}

struct block_device *block_find_label(const char *label)
{
    mutex_lock(&lock);
    struct block_device *b = all;
    while (b && !(b->disk && string_equal(b->label, label)))
        b = b->next;
    if (b)
        node_get(&b->node);
    mutex_unlock(&lock);
    return b;
}

void block_print(void)
{
    mutex_lock(&lock);
    for (struct block_device *b = all; b; b = b->next) {
        kprintf(b->disk ? "    /dev/%-8s " : "  /dev/%-10s ", b->name);
        print_size_column(b->node.size);
        kprintf("  %s%s%s\n", b->disk ? b->kind : "", b->disk && b->label[0] ? ", " : "",
                b->label);
    }
    if (!all)
        kprintf("  no disk found\n");
    mutex_unlock(&lock);
}

struct block_device *block_from_node(struct node *n)
{
    return n->operations == &operations ? (struct block_device *)n : 0;
}
