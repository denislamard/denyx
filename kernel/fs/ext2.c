// kernel/fs/ext2.c : le système de fichiers ext2
//
// Le disque est découpé en blocs (1, 2 ou 4 Ko), et les blocs en groupes :
//
//   [ superbloc ][ groupes ][ blocs libres ][ inodes libres ][ inodes ][ données ]
//
//   superbloc       tailles et comptes de tout le système de fichiers
//   groupes         où sont les quatre parties suivantes, pour chaque groupe
//   ... libres      un bit par bloc ou par inode : 1 = occupé
//   inode           un fichier : type, taille, dates, et la liste de ses blocs
//
// Un inode n'a pas de nom : le nom est dans le dossier, qui est un fichier dont
// le contenu est une suite d'entrées « numéro d'inode, nom ».
//
// Toutes les lectures passent par un cache de blocs. Les modifications y restent
// un moment, puis partent ensemble sur le disque (commit). Pendant cet envoi, le
// superbloc dit « pas propre » : si le courant est coupé au milieu, on le saura.
//
// Le disque peut contenir n'importe quoi : aucun numéro lu n'est cru sur parole.
#include "fs/ext2.h"
#include "drivers/rtc.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "lib/units.h"
#include "mm/heap.h"
#include "sync/mutex.h"

// ── Sur le disque ──
struct superblock {
    uint32_t inode_count, block_count, reserved_blocks, free_blocks, free_inodes;
    uint32_t first_data_block, block_size_log, fragment_size_log;
    uint32_t blocks_per_group, fragments_per_group, inodes_per_group;
    uint32_t mount_time, write_time;
    uint16_t mount_count, max_mounts, magic, state, errors, minor;
    uint32_t last_check, check_interval, creator, revision;
    uint16_t reserved_uid, reserved_gid;
    uint32_t first_inode;
    uint16_t inode_size, group;
    uint32_t compatible, incompatible, read_only_compatible;
    uint8_t rest[1024 - 104];
};
_Static_assert(sizeof(struct superblock) == 1024, "superblock: wrong size");

#define SUPERBLOCK_AT   1024
#define MAGIC           0xEF53
#define STATE_CLEAN     1
#define ROOT_INODE      2
// Des fonctions ajoutées après coup. Celles-ci ne gênent pas.
#define FILE_TYPES      2u              // le type est aussi dans le dossier
#define KNOWN_READ_ONLY 3u              // copies du superbloc, gros fichiers

struct group {
    uint32_t block_bitmap, inode_bitmap, inode_table;
    uint16_t free_blocks, free_inodes, directories, padding;
    uint32_t reserved[3];
};

#define DIRECT_BLOCKS   12
struct inode {
    uint16_t mode, uid;
    uint32_t size, access_time, change_time, modify_time, delete_time;
    uint16_t gid, links;
    uint32_t sectors;                   // place occupée, en morceaux de 512 octets
    uint32_t flags, system;
    uint32_t blocks[15];                // 12 directs, puis 3 arbres
    uint32_t generation, attributes, size_high, fragment;
    uint16_t unused, uid_high, gid_high, unused2[3];
};
_Static_assert(sizeof(struct inode) == 128, "inode: wrong size");
#define MODE_TYPE       0xF000
#define MODE_FILE       0x8000
#define MODE_DIRECTORY  0x4000
#define FLAG_INDEXED    0x1000          // dossier avec un index, qu'on ignore

struct entry {
    uint32_t inode;                     // 0 = place libre
    uint16_t size;                      // jusqu'à l'entrée suivante
    uint8_t name_length, type;
    char name[];
};
#define ENTRY_SIZE(name_length) (((uint32_t)(name_length) + 8 + 3) & ~3u)
#define MAX_NAME        255
#define MAX_LINKS       32000
#define MAX_FILE_SIZE   0x7FFFFFFFull

// ── En mémoire ──
struct buffer {                         // un bloc du disque, dans le cache
    struct buffer *next;                // dans sa case de la table
    uint32_t block;
    int dirty;                          // modifié, pas encore sur le disque
    uint64_t last_use;
    uint8_t *data;
};
#define BUFFERS         512
#define BUCKETS         256
// Au-delà, on envoie sans attendre. Le reste du cache doit suffire à tout ce
// qu'une seule opération peut toucher.
#define MAX_DIRTY       256
#define RUN_SIZE        32768u          // blocs voisins envoyés ensemble
#define SYNC_MS         500

struct ext2 {
    struct mutex lock;                  // une seule opération à la fois
    struct block_device *device;
    struct superblock super;
    struct group *groups;
    uint32_t block_size, group_count, groups_size;
    int read_only, failed;              // failed : une écriture a échoué
    int changed;                        // il y a quelque chose à envoyer
    struct buffer buffers[BUFFERS], *buckets[BUCKETS];
    int dirty_count;
    uint64_t clock;                     // avance à chaque usage d'un bloc
    uint32_t next_block;                // où chercher la prochaine place libre
    uint8_t *run;                       // pour envoyer des blocs voisins
    struct file_node *nodes;            // les inodes en service
    struct ext2 *next;
};

struct file_node {
    struct node node;                   // doit rester en premier : voir own()
    struct ext2 *fs;
    uint32_t number;
    struct inode inode;
    struct file_node *next;
};

static const struct node_operations operations;
static struct ext2 *all;                // jamais retirés
static struct spinlock all_lock;

static struct file_node *own(struct node *n)
{
    return (struct file_node *)n;
}

static int damaged(struct ext2 *fs, const char *what, uint32_t n)
{
    if (!fs->read_only)
        kprintf("ext2: %s: %s (%u), now read-only\n", fs->device->name, what, n);
    fs->read_only = 1;                  // ne pas aggraver les dégâts
    return ERROR_IO;
}

// ── Le cache de blocs ── (toujours avec le verrou du système de fichiers)
static int compare_blocks(const struct buffer *a, const struct buffer *b)
{
    return a->block < b->block ? -1 : a->block > b->block;
}

// Trie par numéro de bloc (tri par tas : court, et jamais lent)
static void sort_buffers(struct buffer **list, int count)
{
    for (int end = count, start = count / 2; end > 1;) {
        if (start > 0)
            start--;
        else {
            end--;
            struct buffer *t = list[0];
            list[0] = list[end];
            list[end] = t;
        }
        for (int root = start, child; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && compare_blocks(list[child], list[child + 1]) < 0)
                child++;
            if (compare_blocks(list[root], list[child]) >= 0)
                break;
            struct buffer *t = list[root];
            list[root] = list[child];
            list[child] = t;
        }
    }
}

// Envoie les blocs modifiés, dans l'ordre du disque, les voisins ensemble
static int write_buffers(struct ext2 *fs)
{
    static struct buffer *list[BUFFERS];
    static struct mutex list_lock;      // partagé entre tous les ext2
    int count = 0, error = 0;
    mutex_lock(&list_lock);
    for (int i = 0; i < BUFFERS; i++)
        if (fs->buffers[i].dirty)
            list[count++] = &fs->buffers[i];
    sort_buffers(list, count);
    for (int i = 0; i < count && !error;) {
        uint32_t n = 0, most = RUN_SIZE / fs->block_size;
        while (n < most && i + (int)n < count && list[i + (int)n]->block == list[i]->block + n) {
            memcpy(fs->run + n * fs->block_size, list[i + (int)n]->data, fs->block_size);
            n++;
        }
        error = block_write_bytes(fs->device, fs->run,
                                  (uint64_t)list[i]->block * fs->block_size,
                                  n * fs->block_size);
        for (; n > 0 && !error; n--, i++) {
            list[i]->dirty = 0;
            fs->dirty_count--;
        }
    }
    mutex_unlock(&list_lock);
    return error;
}

static int write_super(struct ext2 *fs, uint16_t state)
{
    fs->super.state = state;
    int error = block_write_bytes(fs->device, &fs->super, SUPERBLOCK_AT, sizeof(fs->super));
    return error ? error : block_flush(fs->device);
}

static int commit(struct ext2 *fs)
{
    if (fs->failed)
        return ERROR_IO;
    if (!fs->changed)
        return 0;
    fs->super.write_time = time_now();
    int error = write_super(fs, 0);
    if (!error)
        error = write_buffers(fs);
    if (!error)
        error = block_write_bytes(fs->device, fs->groups,
                                  (uint64_t)(fs->super.first_data_block + 1) * fs->block_size,
                                  fs->groups_size);
    if (!error)
        error = block_flush(fs->device);
    if (!error)
        error = write_super(fs, STATE_CLEAN);
    if (error) {
        kprintf("ext2: %s: cannot write: %s\n", fs->device->name, error_text(error));
        fs->failed = fs->read_only = 1;
        return error;
    }
    fs->changed = 0;
    return 0;
}

static void set_dirty(struct ext2 *fs, struct buffer *b)
{
    if (!b->dirty)
        fs->dirty_count++;
    b->dirty = 1;
    fs->changed = 1;
}

static struct buffer **find_buffer(struct ext2 *fs, uint32_t block)
{
    struct buffer **p = &fs->buckets[block % BUCKETS];
    while (*p && (*p)->block != block)
        p = &(*p)->next;
    return p;
}

// Le bloc du cache qui sert le moins, à réutiliser
static struct buffer *recycle(struct ext2 *fs)
{
    struct buffer *oldest = 0;
    for (int i = 0; i < BUFFERS; i++) {
        struct buffer *b = &fs->buffers[i];
        if (!b->dirty && (!oldest || b->last_use < oldest->last_use))
            oldest = b;
    }
    if (!oldest)
        return 0;
    if (!oldest->data && !(oldest->data = kmalloc(fs->block_size)))
        return 0;
    if (oldest->block) {
        struct buffer **p = find_buffer(fs, oldest->block);
        if (*p == oldest)
            *p = oldest->next;
        oldest->block = 0;
    }
    return oldest;
}

// Le contenu d'un bloc, ou 0 en cas d'erreur. Reste valable jusqu'à la fin de
// l'opération en cours. Avec `new`, le bloc part de zéro au lieu d'être lu.
static struct buffer *get_block(struct ext2 *fs, uint32_t block, int new)
{
    if (block <= fs->super.first_data_block || block >= fs->super.block_count) {
        damaged(fs, "invalid block number", block);
        return 0;
    }
    struct buffer *b = *find_buffer(fs, block);
    if (!b) {
        if (!(b = recycle(fs)))
            return 0;
        if (!new && block_read_bytes(fs->device, b->data, (uint64_t)block * fs->block_size,
                                     fs->block_size) != fs->block_size)
            return 0;
        b->block = block;
        b->next = fs->buckets[block % BUCKETS];
        fs->buckets[block % BUCKETS] = b;
    }
    b->last_use = ++fs->clock;
    if (new) {
        memset(b->data, 0, fs->block_size);
        set_dirty(fs, b);
    }
    return b;
}

// ── Places libres ──

// Prend le premier bit à 0 à partir de `start`, en revenant au début. Renvoie
// son numéro, ou -1.
static int64_t take_bit(struct ext2 *fs, struct buffer *b, uint32_t start, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        uint32_t bit = (start + i) % count;
        if (!(b->data[bit / 8] >> bit % 8 & 1)) {
            b->data[bit / 8] |= (uint8_t)(1 << bit % 8);
            set_dirty(fs, b);
            return bit;
        }
    }
    return -1;
}

static int clear_bit(struct ext2 *fs, uint32_t bitmap, uint32_t bit, const char *what)
{
    struct buffer *b = get_block(fs, bitmap, 0);
    if (!b)
        return ERROR_IO;
    if (!(b->data[bit / 8] >> bit % 8 & 1))
        return damaged(fs, what, bit);
    b->data[bit / 8] &= (uint8_t)~(1 << bit % 8);
    set_dirty(fs, b);
    return 0;
}

// Un nouveau bloc, rempli de zéros. Le cherche juste après le précédent, pour
// que les blocs d'un fichier se suivent.
static struct buffer *new_block(struct ext2 *fs, struct file_node *owner, int *error)
{
    const struct superblock *s = &fs->super;
    *error = ERROR_NO_SPACE;
    uint32_t start = fs->next_block > s->first_data_block && fs->next_block < s->block_count
                   ? fs->next_block - s->first_data_block : 0;
    for (uint32_t i = 0; i <= fs->group_count; i++) {
        uint32_t g = (start / s->blocks_per_group + i) % fs->group_count;
        uint32_t first = s->first_data_block + g * s->blocks_per_group;
        uint32_t count = s->block_count - first;        // le dernier est plus court
        if (count > s->blocks_per_group)
            count = s->blocks_per_group;
        if (!fs->groups[g].free_blocks)
            continue;
        struct buffer *bitmap = get_block(fs, fs->groups[g].block_bitmap, 0);
        if (!bitmap) {
            *error = ERROR_IO;
            return 0;
        }
        int64_t bit = take_bit(fs, bitmap, i ? 0 : start % s->blocks_per_group, count);
        if (bit < 0)
            continue;
        uint32_t block = first + (uint32_t)bit;
        fs->groups[g].free_blocks--;
        fs->super.free_blocks--;
        fs->next_block = block + 1;
        owner->inode.sectors += fs->block_size / 512;
        struct buffer *b = get_block(fs, block, 1);
        *error = b ? 0 : ERROR_IO;
        return b;
    }
    return 0;
}

static int free_block(struct ext2 *fs, struct file_node *owner, uint32_t block)
{
    if (block <= fs->super.first_data_block || block >= fs->super.block_count)
        return damaged(fs, "invalid block number", block);
    uint32_t n = block - fs->super.first_data_block, g = n / fs->super.blocks_per_group;
    int error = clear_bit(fs, fs->groups[g].block_bitmap, n % fs->super.blocks_per_group,
                          "block already free");
    if (error)
        return error;
    fs->groups[g].free_blocks++;
    fs->super.free_blocks++;
    owner->inode.sectors -= fs->block_size / 512;
    // Inutile de l'envoyer sur le disque
    struct buffer **p = find_buffer(fs, block), *b = *p;
    if (b) {
        *p = b->next;
        b->block = 0;
        b->last_use = 0;
        fs->dirty_count -= b->dirty;
        b->dirty = 0;
    }
    return 0;
}

// ── Les inodes ──
static struct inode *inode_on_disk(struct ext2 *fs, uint32_t number, struct buffer **b)
{
    if (number < 1 || number > fs->super.inode_count) {
        damaged(fs, "invalid inode number", number);
        return 0;
    }
    uint32_t g = (number - 1) / fs->super.inodes_per_group;
    uint64_t at = (uint64_t)((number - 1) % fs->super.inodes_per_group) * fs->super.inode_size;
    *b = get_block(fs, fs->groups[g].inode_table + (uint32_t)(at / fs->block_size), 0);
    return *b ? (struct inode *)((*b)->data + at % fs->block_size) : 0;
}

static int save_inode(struct file_node *n)
{
    struct buffer *b;
    struct inode *i = inode_on_disk(n->fs, n->number, &b);
    if (!i)
        return ERROR_IO;
    n->inode.size = (uint32_t)n->node.size;
    *i = n->inode;
    set_dirty(n->fs, b);
    return 0;
}

static int increment_if_used(struct node *n)
{
    int now = __atomic_load_n(&n->references, __ATOMIC_RELAXED);
    while (now > 0)
        if (__atomic_compare_exchange_n(&n->references, &now, now + 1, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED))
            return 1;
    return 0;                           // en train d'être rendu : ne plus y toucher
}

// Le nœud d'un inode : celui déjà en service s'il y en a un, sinon un nouveau
static int get_node(struct ext2 *fs, uint32_t number, struct node **found)
{
    for (struct file_node *n = fs->nodes; n; n = n->next)
        if (n->number == number && increment_if_used(&n->node)) {
            *found = &n->node;
            return 0;
        }
    struct buffer *b;
    struct inode *i = inode_on_disk(fs, number, &b);
    if (!i)
        return ERROR_IO;
    int type = i->mode & MODE_TYPE;
    if (!i->links)
        return damaged(fs, "a name points to a deleted file", number);
    if (type != MODE_FILE && type != MODE_DIRECTORY)
        return ERROR_INVALID;           // lien symbolique... : pas encore géré
    struct file_node *n = kmalloc(sizeof(*n));
    if (!n)
        return ERROR_NO_MEMORY;
    memset(n, 0, sizeof(*n));
    n->node.operations = &operations;
    n->node.type = type == MODE_FILE ? NODE_FILE : NODE_DIRECTORY;
    n->node.size = i->size | (type == MODE_FILE ? (uint64_t)i->size_high << 32 : 0);
    n->node.references = 1;
    n->fs = fs;
    n->number = number;
    n->inode = *i;
    n->next = fs->nodes;
    fs->nodes = n;
    *found = &n->node;
    return 0;
}

// Le numéro du bloc n° `index` d'un fichier, ou 0 s'il n'y en a pas (un trou se
// lit comme des zéros). Avec `create`, il est ajouté.
//
// Les 12 premiers numéros sont dans l'inode. Les suivants sont dans un bloc
// entier de numéros, puis dans un bloc de blocs de numéros, puis trois niveaux.
static int find_block(struct file_node *n, uint32_t index, int create, uint32_t *block)
{
    struct ext2 *fs = n->fs;
    uint64_t per_block = fs->block_size / 4, rest = index, reach = 1;
    int levels = 0;
    uint32_t *place;
    struct buffer *holder = 0;          // le bloc où se trouve `place`, 0 = l'inode

    if (rest < DIRECT_BLOCKS)
        place = &n->inode.blocks[rest];
    else {
        rest -= DIRECT_BLOCKS;
        for (levels = 1, reach = per_block; rest >= reach; levels++, reach *= per_block) {
            if (levels == 3)
                return ERROR_INVALID;
            rest -= reach;
        }
        place = &n->inode.blocks[DIRECT_BLOCKS + levels - 1];
    }
    for (;; levels--) {
        struct buffer *b = 0;
        if (!*place) {
            int error;
            *block = 0;
            if (!create)
                return 0;
            if (!(b = new_block(fs, n, &error)))
                return error;
            *place = b->block;
            if (holder)
                set_dirty(fs, holder);
        }
        if (levels == 0) {
            *block = *place;
            return 0;
        }
        if (!b && !(b = get_block(fs, *place, 0)))
            return ERROR_IO;
        reach /= per_block;
        place = (uint32_t *)b->data + rest / reach;
        rest %= reach;
        holder = b;
    }
}

static int free_tree(struct file_node *n, uint32_t block, int levels)
{
    int error = 0;
    if (!block)
        return 0;
    if (levels > 0)
        for (uint32_t i = 0; i < n->fs->block_size / 4 && !error; i++) {
            // Relire à chaque fois : libérer a pu chasser ce bloc du cache
            struct buffer *b = get_block(n->fs, block, 0);
            error = b ? free_tree(n, ((uint32_t *)b->data)[i], levels - 1) : ERROR_IO;
        }
    return error ? error : free_block(n->fs, n, block);
}

static int free_content(struct file_node *n)
{
    int error = 0;
    for (int i = 0; i < 15 && !error; i++) {
        error = free_tree(n, n->inode.blocks[i], i < DIRECT_BLOCKS ? 0 : i - DIRECT_BLOCKS + 1);
        n->inode.blocks[i] = 0;
    }
    n->node.size = 0;
    n->inode.size_high = 0;
    return error;
}

// ── Les fichiers ──
static int64_t read(struct node *node, void *buffer, uint64_t offset, uint64_t count)
{
    struct file_node *n = own(node);
    struct ext2 *fs = n->fs;
    uint64_t done = 0;
    int error = 0;
    mutex_lock(&fs->lock);
    if (offset >= node->size)
        count = 0;
    else if (count > node->size - offset)
        count = node->size - offset;
    while (done < count) {
        uint64_t at = offset + done, skip = at % fs->block_size;
        uint64_t length = fs->block_size - skip < count - done ? fs->block_size - skip
                                                              : count - done;
        uint32_t block;
        if ((error = find_block(n, (uint32_t)(at / fs->block_size), 0, &block)))
            break;
        if (!block)
            memset((uint8_t *)buffer + done, 0, length);
        else {
            struct buffer *b = get_block(fs, block, 0);
            if (!b) {
                error = ERROR_IO;
                break;
            }
            memcpy((uint8_t *)buffer + done, b->data + skip, length);
        }
        done += length;
    }
    mutex_unlock(&fs->lock);
    return done ? (int64_t)done : error;
}

static int64_t write_locked(struct file_node *n, const uint8_t *buffer, uint64_t offset,
                            uint64_t count)
{
    struct ext2 *fs = n->fs;
    uint64_t done = 0;
    int error = 0;
    if (offset == AT_END)
        offset = n->node.size;
    if (offset > MAX_FILE_SIZE || count > MAX_FILE_SIZE - offset)
        return ERROR_INVALID;
    while (done < count) {
        uint64_t at = offset + done, skip = at % fs->block_size;
        uint64_t length = fs->block_size - skip < count - done ? fs->block_size - skip
                                                              : count - done;
        uint32_t block;
        if ((error = find_block(n, (uint32_t)(at / fs->block_size), 1, &block)))
            break;
        // Un bloc remplacé en entier n'a pas besoin d'être lu
        struct buffer *b = get_block(fs, block, length == fs->block_size);
        if (!b) {
            error = ERROR_IO;
            break;
        }
        memcpy(b->data + skip, buffer + done, length);
        set_dirty(fs, b);
        done += length;
        if (offset + done > n->node.size)
            n->node.size = offset + done;
        if (fs->dirty_count > MAX_DIRTY) {
            save_inode(n);
            if ((error = commit(fs)))
                break;
        }
    }
    if (done)
        n->inode.modify_time = n->inode.change_time = time_now();
    int save_error = save_inode(n);     // même en cas d'échec : des blocs sont pris
    return done && !fs->failed ? (int64_t)done : error ? error : save_error;
}

static int64_t write(struct node *node, const void *buffer, uint64_t offset, uint64_t count)
{
    struct file_node *n = own(node);
    mutex_lock(&n->fs->lock);
    int64_t result = n->fs->read_only ? ERROR_READ_ONLY
                   : count == 0 ? 0 : write_locked(n, buffer, offset, count);
    mutex_unlock(&n->fs->lock);
    return result;
}

static int truncate(struct node *node)
{
    struct file_node *n = own(node);
    mutex_lock(&n->fs->lock);
    int error = n->fs->read_only ? ERROR_READ_ONLY : free_content(n);
    if (!error) {
        n->inode.modify_time = n->inode.change_time = time_now();
        error = save_inode(n);
    }
    mutex_unlock(&n->fs->lock);
    return error;
}

// ── Les dossiers ──

// Un bloc d'un dossier, dont chaque entrée a été vérifiée
static int directory_block(struct file_node *d, uint32_t index, struct buffer **b)
{
    struct ext2 *fs = d->fs;
    uint32_t block;
    int error = find_block(d, index, 0, &block);
    if (error)
        return error;
    if (!block || !(*b = get_block(fs, block, 0)))
        return block ? ERROR_IO : damaged(fs, "hole in a directory", d->number);
    for (uint32_t at = 0; at < fs->block_size;) {
        const struct entry *e = (const struct entry *)((*b)->data + at);
        if (fs->block_size - at < 8 || e->size < 8 || e->size % 4
            || e->size > fs->block_size - at || ENTRY_SIZE(e->name_length) > e->size)
            return damaged(fs, "damaged directory", d->number);
        at += e->size;
    }
    return 0;
}

static uint32_t directory_blocks(const struct file_node *d)
{
    return (uint32_t)(d->node.size / d->fs->block_size);
}

// Cherche un nom. `previous` reçoit l'entrée d'avant dans le même bloc, ou 0.
static int find_entry(struct file_node *d, const char *name, struct buffer **b,
                      struct entry **found, struct entry **previous)
{
    size_t length = string_length(name);
    for (uint32_t i = 0; i < directory_blocks(d); i++) {
        int error = directory_block(d, i, b);
        if (error)
            return error;
        *previous = 0;
        for (uint32_t at = 0; at < d->fs->block_size;) {
            struct entry *e = (struct entry *)((*b)->data + at);
            if (e->inode && e->name_length == length && memory_equal(e->name, name, length)) {
                *found = e;
                return 0;
            }
            *previous = e;
            at += e->size;
        }
    }
    return ERROR_NOT_FOUND;
}

static void fill_entry(struct ext2 *fs, struct entry *e, uint32_t number, const char *name,
                       enum node_type type)
{
    e->inode = number;
    e->name_length = (uint8_t)string_length(name);
    e->type = !(fs->super.incompatible & FILE_TYPES) ? 0 : type == NODE_DIRECTORY ? 2 : 1;
    memcpy(e->name, name, e->name_length);
}

static void directory_changed(struct file_node *d)
{
    // L'index n'est plus à jour. Sans lui, Linux parcourt tout le dossier.
    d->inode.flags &= ~FLAG_INDEXED;
    d->inode.modify_time = d->inode.change_time = time_now();
}

// Ajoute un nom qui n'existe pas encore. Une entrée est souvent plus grande que
// nécessaire, surtout la dernière du bloc : on la coupe en deux.
static int add_entry(struct file_node *d, const char *name, uint32_t number,
                     enum node_type type)
{
    struct ext2 *fs = d->fs;
    uint32_t needed = ENTRY_SIZE(string_length(name));
    struct buffer *b;
    int error;
    for (uint32_t i = 0; i < directory_blocks(d); i++) {
        if ((error = directory_block(d, i, &b)))
            return error;
        for (uint32_t at = 0; at < fs->block_size;) {
            struct entry *e = (struct entry *)(b->data + at);
            uint32_t used = e->inode ? ENTRY_SIZE(e->name_length) : 0;
            if (e->size - used >= needed) {
                struct entry *new = (struct entry *)(b->data + at + used);
                uint16_t size = (uint16_t)(e->size - used);
                if (used)
                    e->size = (uint16_t)used;
                new->size = size;
                fill_entry(fs, new, number, name, type);
                set_dirty(fs, b);
                directory_changed(d);
                return 0;
            }
            at += e->size;
        }
    }
    uint32_t block;                     // aucun bloc n'a de place : un de plus
    if ((error = find_block(d, directory_blocks(d), 1, &block)))
        return error;
    if (!(b = get_block(fs, block, 1)))
        return ERROR_IO;
    struct entry *e = (struct entry *)b->data;
    e->size = (uint16_t)fs->block_size;
    fill_entry(fs, e, number, name, type);
    d->node.size += fs->block_size;
    directory_changed(d);
    return 0;
}

static int find(struct node *directory, const char *name, struct node **found)
{
    struct file_node *d = own(directory);
    struct buffer *b;
    struct entry *e, *previous;
    mutex_lock(&d->fs->lock);
    int error = find_entry(d, name, &b, &e, &previous);
    if (!error)
        error = get_node(d->fs, e->inode, found);
    mutex_unlock(&d->fs->lock);
    return error;
}

static int list(struct node *directory, uint64_t position, struct directory_entry *out)
{
    struct file_node *d = own(directory);
    struct buffer *b;
    int result = 0;
    mutex_lock(&d->fs->lock);
    for (uint32_t i = 0; i < directory_blocks(d) && !result; i++) {
        if ((result = directory_block(d, i, &b)))
            break;
        for (uint32_t at = 0; at < d->fs->block_size;) {
            const struct entry *e = (const struct entry *)(b->data + at);
            at += e->size;
            int special = (e->name_length == 1 && e->name[0] == '.')
                       || (e->name_length == 2 && e->name[0] == '.' && e->name[1] == '.');
            if (!e->inode || special || position-- > 0)
                continue;
            memcpy(out->name, e->name, e->name_length);
            out->name[e->name_length] = 0;
            struct buffer *holder;
            const struct inode *inode = inode_on_disk(d->fs, e->inode, &holder);
            if (!inode) {
                result = ERROR_IO;
                break;
            }
            int type = inode->mode & MODE_TYPE;
            out->type = type == MODE_FILE ? NODE_FILE
                      : type == MODE_DIRECTORY ? NODE_DIRECTORY : NODE_DEVICE;
            out->size = inode->size;
            result = 1;
            break;
        }
    }
    mutex_unlock(&d->fs->lock);
    return result;
}

// ── Créer et effacer ──
static int new_inode(struct ext2 *fs, uint32_t near, const struct new_file *new, uint32_t *number)
{
    enum node_type type = new->type;
    uint32_t per_group = fs->super.inodes_per_group, start = (near - 1) / per_group;
    for (uint32_t i = 0; i < fs->group_count; i++) {
        uint32_t g = (start + i) % fs->group_count;
        if (!fs->groups[g].free_inodes)
            continue;
        struct buffer *b = get_block(fs, fs->groups[g].inode_bitmap, 0);
        if (!b)
            return ERROR_IO;
        int64_t bit = take_bit(fs, b, 0, per_group);
        if (bit < 0)
            continue;
        *number = g * per_group + (uint32_t)bit + 1;
        if (*number < fs->super.first_inode)
            return damaged(fs, "reserved inode marked free", *number);
        fs->groups[g].free_inodes--;
        fs->super.free_inodes--;
        fs->groups[g].directories += type == NODE_DIRECTORY;

        struct inode *inode = inode_on_disk(fs, *number, &b);
        if (!inode)
            return ERROR_IO;
        memset(inode, 0, fs->super.inode_size);
        inode->mode = (uint16_t)((type == NODE_DIRECTORY ? MODE_DIRECTORY : MODE_FILE) | new->mode);
        inode->uid = (uint16_t)new->uid;
        inode->gid = (uint16_t)new->gid;
        inode->uid_high = (uint16_t)(new->uid >> 16);
        inode->gid_high = (uint16_t)(new->gid >> 16);
        inode->links = 1;
        inode->access_time = inode->change_time = inode->modify_time = time_now();
        set_dirty(fs, b);
        return 0;
    }
    return ERROR_NO_SPACE;
}

// Rend l'inode d'un fichier sans nom, et tout son contenu
static int free_inode(struct file_node *n)
{
    struct ext2 *fs = n->fs;
    int error = free_content(n);
    n->inode.delete_time = time_now();
    n->inode.links = 0;
    if (!error)
        error = save_inode(n);
    uint32_t g = (n->number - 1) / fs->super.inodes_per_group;
    if (!error)
        error = clear_bit(fs, fs->groups[g].inode_bitmap,
                          (n->number - 1) % fs->super.inodes_per_group, "inode already free");
    if (error)
        return error;
    fs->groups[g].free_inodes++;
    fs->super.free_inodes++;
    fs->groups[g].directories -= n->node.type == NODE_DIRECTORY;
    return 0;
}

static int create_locked(struct file_node *d, const char *name, const struct new_file *new,
                         struct node **created)
{
    enum node_type type = new->type;
    struct ext2 *fs = d->fs;
    struct buffer *b;
    struct entry *e, *previous;
    uint32_t number;
    if (fs->read_only)
        return ERROR_READ_ONLY;
    if (type != NODE_FILE && type != NODE_DIRECTORY)
        return ERROR_INVALID;
    if (!d->inode.links)
        return ERROR_NOT_FOUND;         // ce dossier vient d'être effacé
    int error = find_entry(d, name, &b, &e, &previous);
    if (error != ERROR_NOT_FOUND)
        return error ? error : ERROR_EXISTS;
    if ((error = new_inode(fs, d->number, new, &number))
        || (error = get_node(fs, number, created)))
        return error;

    // Le nom en dernier : si la place manque avant, il n'y a qu'à rendre l'inode
    struct file_node *n = own(*created);
    if (type == NODE_DIRECTORY) {
        error = add_entry(n, ".", number, NODE_DIRECTORY);
        if (!error)
            error = add_entry(n, "..", d->number, NODE_DIRECTORY);
        n->inode.links = 2;             // son nom, et « . »
    }
    if (!error)
        error = add_entry(d, name, number, type);
    if (!error && type == NODE_DIRECTORY)
        d->inode.links++;               // le « .. » du nouveau dossier
    int save_error = save_inode(d);
    if (error)
        n->inode.links = 0;             // rendu par release, avec le nœud
    else
        error = save_inode(n);
    return error ? error : save_error;
}

static int create(struct node *directory, const char *name, const struct new_file *new,
                  struct node **created)
{
    struct ext2 *fs = own(directory)->fs;
    *created = 0;
    mutex_lock(&fs->lock);
    int error = create_locked(own(directory), name, new, created);
    mutex_unlock(&fs->lock);
    if (error && *created)
        node_put(*created);
    return error;
}

// Un nom de plus pour un fichier : une entrée de plus avec le même numéro
static int link_locked(struct file_node *d, const char *name, struct file_node *n)
{
    struct buffer *b;
    struct entry *e, *previous;
    if (n->fs != d->fs)
        return ERROR_OTHER_DISK;
    if (d->fs->read_only)
        return ERROR_READ_ONLY;
    if (!d->inode.links || !n->inode.links)
        return ERROR_NOT_FOUND;
    if (n->inode.links == MAX_LINKS)
        return ERROR_NO_SPACE;
    int error = find_entry(d, name, &b, &e, &previous);
    if (error != ERROR_NOT_FOUND)
        return error ? error : ERROR_EXISTS;
    error = add_entry(d, name, n->number, n->node.type);
    if (!error) {
        n->inode.links++;
        n->inode.change_time = time_now();
        error = save_inode(n);
    }
    int save_error = save_inode(d);
    return error ? error : save_error;
}

static int link(struct node *directory, const char *name, struct node *n)
{
    struct ext2 *fs = own(directory)->fs;
    mutex_lock(&fs->lock);
    int error = link_locked(own(directory), name, own(n));
    mutex_unlock(&fs->lock);
    return error;
}

static int is_empty(struct file_node *d, int *empty)
{
    struct buffer *b;
    *empty = 1;
    for (uint32_t i = 0; i < directory_blocks(d); i++) {
        int error = directory_block(d, i, &b);
        if (error)
            return error;
        for (uint32_t at = 0; at < d->fs->block_size;) {
            const struct entry *e = (const struct entry *)(b->data + at);
            if (e->inode && !(e->name_length <= 2 && e->name[0] == '.'
                              && (e->name_length == 1 || e->name[1] == '.')))
                *empty = 0;
            at += e->size;
        }
    }
    return 0;
}

// L'entrée d'avant avale celle-ci. La première d'un bloc devient libre.
static int remove_entry(struct file_node *d, const char *name)
{
    struct buffer *b;
    struct entry *e, *previous;
    int error = find_entry(d, name, &b, &e, &previous);
    if (error)
        return error;
    if (previous)
        previous->size = (uint16_t)(previous->size + e->size);
    else
        e->inode = 0;
    set_dirty(d->fs, b);
    directory_changed(d);
    return 0;
}

static int remove_locked(struct file_node *d, const char *name, struct node **removed)
{
    struct ext2 *fs = d->fs;
    struct buffer *b;
    struct entry *e, *previous;
    int empty = 1;
    if (fs->read_only)
        return ERROR_READ_ONLY;
    int error = find_entry(d, name, &b, &e, &previous);
    if (error || (error = get_node(fs, e->inode, removed)))
        return error;
    struct file_node *n = own(*removed);
    if (n->inode.attributes)
        return ERROR_INVALID;           // attributs étendus : pas gérés
    if (n->node.type == NODE_DIRECTORY && (error = is_empty(n, &empty)))
        return error;
    if (!empty)
        return ERROR_NOT_EMPTY;

    if ((error = remove_entry(d, name)))
        return error;
    n->inode.change_time = time_now();
    if (n->node.type == NODE_DIRECTORY) {
        n->inode.links = 0;
        d->inode.links--;
    } else
        n->inode.links--;
    error = save_inode(n);
    return error ? error : save_inode(d);
}

static int remove(struct node *directory, const char *name)
{
    struct ext2 *fs = own(directory)->fs;
    struct node *removed = 0;
    mutex_lock(&fs->lock);
    int error = remove_locked(own(directory), name, &removed);
    mutex_unlock(&fs->lock);
    if (removed)
        node_put(removed);              // sans autre utilisateur, il est rendu ici
    return error;
}

// Ce nom désigne désormais n
static int change_entry(struct file_node *d, const char *name, const struct file_node *n)
{
    struct buffer *b;
    struct entry *e, *previous;
    int error = find_entry(d, name, &b, &e, &previous);
    if (error)
        return error;
    char copy[NAME_SIZE];               // fill_entry écrit sur le nom de l'entrée
    memcpy(copy, name, string_length(name) + 1);
    fill_entry(d->fs, e, n->number, copy, n->node.type);
    set_dirty(d->fs, b);
    directory_changed(d);
    return 0;
}

// `moved` et `replaced` sont à rendre après le verrou
static int rename_locked(struct file_node *d, const char *name, struct file_node *td,
                         const char *target, struct node **moved, struct node **replaced)
{
    struct ext2 *fs = d->fs;
    struct buffer *b;
    struct entry *e, *previous;
    int empty = 1;
    if (td->fs != fs)
        return ERROR_OTHER_DISK;
    if (fs->read_only)
        return ERROR_READ_ONLY;
    if (!td->inode.links)
        return ERROR_NOT_FOUND;         // ce dossier vient d'être effacé
    int error = find_entry(d, name, &b, &e, &previous);
    if (error || (error = get_node(fs, e->inode, moved)))
        return error;
    struct file_node *n = own(*moved), *old = 0;
    int is_directory = n->node.type == NODE_DIRECTORY;

    error = find_entry(td, target, &b, &e, &previous);
    if (error && error != ERROR_NOT_FOUND)
        return error;
    if (!error) {
        if (e->inode == n->number)      // sur lui-même : rien à faire
            return 0;
        if ((error = get_node(fs, e->inode, replaced)))
            return error;
        old = own(*replaced);
        int over_directory = old->node.type == NODE_DIRECTORY;
        if (old->inode.attributes)
            return ERROR_INVALID;       // attributs étendus : pas gérés
        if (is_directory != over_directory)
            return over_directory ? ERROR_IS_DIRECTORY : ERROR_NOT_DIRECTORY;
        if (over_directory && (error = is_empty(old, &empty)))
            return error;
        if (!empty)
            return ERROR_NOT_EMPTY;
    }

    // Le nouveau nom d'abord : s'il n'y a pas la place, rien n'a changé
    error = old ? change_entry(td, target, n) : add_entry(td, target, n->number, n->node.type);
    if (!error)
        error = remove_entry(d, name);
    if (!error && old) {
        old->inode.links = is_directory ? 0 : old->inode.links - 1;
        td->inode.links -= is_directory;
        old->inode.change_time = time_now();
        error = save_inode(old);
    }
    if (!error && is_directory && d != td) {            // son « .. » change de dossier
        error = change_entry(n, "..", td);
        d->inode.links--;
        td->inode.links++;
    }
    n->inode.change_time = time_now();
    struct file_node *changed[] = { n, d, td };
    for (int i = 0; i < 3; i++) {
        int save_error = save_inode(changed[i]);
        error = error ? error : save_error;
    }
    return error;
}

static int rename(struct node *directory, const char *name, struct node *target_directory,
                  const char *target)
{
    struct ext2 *fs = own(directory)->fs;
    struct node *moved = 0, *replaced = 0;
    mutex_lock(&fs->lock);
    int error = rename_locked(own(directory), name, own(target_directory), target,
                              &moved, &replaced);
    mutex_unlock(&fs->lock);
    if (moved)
        node_put(moved);
    if (replaced)
        node_put(replaced);             // sans autre nom ni utilisateur, il est rendu ici
    return error;
}

// ── Les détails ──
static void info(struct node *node, struct file_info *info)
{
    struct file_node *n = own(node);
    mutex_lock(&n->fs->lock);
    info->mode = n->inode.mode & 07777;
    info->uid = n->inode.uid | (uint32_t)n->inode.uid_high << 16;
    info->gid = n->inode.gid | (uint32_t)n->inode.gid_high << 16;
    info->used = (uint64_t)n->inode.sectors * 512;
    info->number = n->number;
    info->links = n->inode.links;
    info->modify_time = n->inode.modify_time;
    info->change_time = n->inode.change_time;
    mutex_unlock(&n->fs->lock);
}

static int change(struct node *node, const struct file_info *info, int what)
{
    struct file_node *n = own(node);
    mutex_lock(&n->fs->lock);
    int error = n->fs->read_only ? ERROR_READ_ONLY : 0;
    if (!error) {
        if (what & CHANGE_TIME)
            n->inode.modify_time = info->modify_time;
        if (what & CHANGE_MODE)
            n->inode.mode = (uint16_t)((n->inode.mode & MODE_TYPE) | info->mode);
        if (what & CHANGE_OWNER) {
            n->inode.uid = (uint16_t)info->uid;
            n->inode.gid = (uint16_t)info->gid;
            n->inode.uid_high = (uint16_t)(info->uid >> 16);
            n->inode.gid_high = (uint16_t)(info->gid >> 16);
        }
        n->inode.change_time = time_now();
        error = save_inode(n);
    }
    mutex_unlock(&n->fs->lock);
    return error;
}

static int disk_info(struct node *node, struct disk_info *info)
{
    struct ext2 *fs = own(node)->fs;
    mutex_lock(&fs->lock);
    for (size_t i = 0; i < sizeof(info->device) - 1 && fs->device->name[i]; i++)
        info->device[i] = fs->device->name[i];
    info->total = (uint64_t)fs->super.block_count * fs->block_size;
    info->free = (uint64_t)fs->super.free_blocks * fs->block_size;
    info->files = fs->super.inode_count;
    info->free_files = fs->super.free_inodes;
    mutex_unlock(&fs->lock);
    return 0;
}

static void release(struct node *node)
{
    struct file_node *n = own(node), **p;
    struct ext2 *fs = n->fs;
    mutex_lock(&fs->lock);
    if (!n->inode.links && !fs->read_only)
        free_inode(n);
    for (p = &fs->nodes; *p != n; p = &(*p)->next)
        ;
    *p = n->next;
    mutex_unlock(&fs->lock);
    kfree(n);
}

static const struct node_operations operations = {
    .read = read, .write = write, .truncate = truncate, .find = find,
    .create = create, .remove = remove, .list = list, .release = release,
    .rename = rename, .info = info, .change = change, .link = link, .disk_info = disk_info,
};

// ── Envoi régulier ──
int ext2_sync_all(void)
{
    int error = 0;
    uint64_t flags = spin_lock(&all_lock);
    struct ext2 *fs = all;              // la liste ne fait que grandir, par le début
    spin_unlock(&all_lock, flags);
    for (; fs; fs = fs->next) {
        mutex_lock(&fs->lock);
        int e = commit(fs);
        mutex_unlock(&fs->lock);
        if (e)
            error = e;
    }
    return error;
}

// Les verrous ne sont jamais rendus : plus rien ne peut être écrit ensuite
void ext2_stop_all(void)
{
    for (struct ext2 *fs = all; fs; fs = fs->next) {
        mutex_lock(&fs->lock);
        commit(fs);
    }
}

static void sync_thread(void *argument)
{
    (void)argument;
    for (;;) {
        thread_sleep_ms(SYNC_MS);
        ext2_sync_all();
    }
}

// ── Ouverture ──
static void close(struct ext2 *fs)
{
    kfree(fs->groups);
    kfree(fs->run);
    kfree(fs);
}

static int check_super(struct ext2 *fs)
{
    struct superblock *s = &fs->super;
    if (s->magic != MAGIC) {
        kprintf("  %s: not ext2\n", fs->device->name);
        return ERROR_INVALID;
    }
    if (s->revision == 0) {             // l'ancienne version n'a pas ces champs
        s->first_inode = 11;
        s->inode_size = 128;
        s->incompatible = s->read_only_compatible = 0;
    }
    if (s->incompatible & ~FILE_TYPES) {
        kprintf("  %s: needs features of ext3 or ext4 (0x%x)\n", fs->device->name,
                s->incompatible & ~FILE_TYPES);
        return ERROR_INVALID;
    }
    fs->block_size = s->block_size_log <= 2 ? 1024u << s->block_size_log : 0;
    if (!fs->block_size || s->first_data_block != (fs->block_size == 1024)
        || !s->blocks_per_group || s->blocks_per_group > fs->block_size * 8
        || !s->inodes_per_group || s->inodes_per_group > fs->block_size * 8
        || s->inode_size < 128 || s->inode_size > fs->block_size
        || s->inode_size & (s->inode_size - 1)
        || s->block_count <= s->first_data_block
        || (uint64_t)s->block_count * fs->block_size > fs->device->node.size) {
        kprintf("  %s: damaged ext2 superblock\n", fs->device->name);
        return ERROR_IO;
    }
    fs->group_count = (s->block_count - s->first_data_block + s->blocks_per_group - 1)
                    / s->blocks_per_group;
    if ((uint64_t)fs->group_count * s->inodes_per_group != s->inode_count) {
        kprintf("  %s: damaged ext2 superblock\n", fs->device->name);
        return ERROR_IO;
    }
    return 0;
}

int ext2_open(struct block_device *device, struct node **root)
{
    // Deux caches pour la même partition se contrediraient, et l'abîmeraient
    uint64_t flags = spin_lock(&all_lock);
    struct ext2 *fs = all;
    while (fs && fs->device != device)
        fs = fs->next;
    spin_unlock(&all_lock, flags);
    if (fs) {
        kprintf("  %s: already in use\n", device->name);
        return ERROR_BUSY;
    }
    if (!(fs = kmalloc(sizeof(*fs))))
        return ERROR_NO_MEMORY;
    memset(fs, 0, sizeof(*fs));
    fs->device = device;
    int error = ERROR_IO;
    if (block_read_bytes(device, &fs->super, SUPERBLOCK_AT, sizeof(fs->super))
            == sizeof(fs->super))
        error = check_super(fs);
    if (error) {
        close(fs);
        return error;
    }
    fs->groups_size = fs->group_count * sizeof(struct group);
    fs->groups = kmalloc(fs->groups_size);
    fs->run = kmalloc(RUN_SIZE);
    if (!fs->groups || !fs->run) {
        close(fs);
        return ERROR_NO_MEMORY;
    }
    const char *why = !device->write ? "this partition is never written"
                    : fs->super.read_only_compatible & ~KNOWN_READ_ONLY ? "unknown features"
                    : fs->super.state != STATE_CLEAN ? "not stopped cleanly, run e2fsck on Linux"
                    : 0;
    fs->read_only = why != 0;
    if (block_read_bytes(device, fs->groups,
                         (uint64_t)(fs->super.first_data_block + 1) * fs->block_size,
                         fs->groups_size) != fs->groups_size)
        error = ERROR_IO;
    if (!error) {
        mutex_lock(&fs->lock);
        error = get_node(fs, ROOT_INODE, root);
        mutex_unlock(&fs->lock);
        if (!error && (*root)->type != NODE_DIRECTORY)
            error = damaged(fs, "the root is not a directory", ROOT_INODE);
    }
    if (error) {                        // cas rare : le cache reste en mémoire
        kprintf("  %s: cannot read the root: %s\n", device->name, error_text(error));
        return error;
    }
    node_get(&device->node);

    kprintf("  %s: ext2, ", device->name);
    print_size((uint64_t)fs->super.block_count * fs->block_size);
    kprintf(", ");
    print_size((uint64_t)fs->super.free_blocks * fs->block_size);
    kprintf(" free%s%s\n", why ? ", read-only: " : "", why ? why : "");

    flags = spin_lock(&all_lock);
    int first = !all;
    fs->next = all;
    all = fs;
    spin_unlock(&all_lock, flags);
    if (first)
        thread_create("sync", sync_thread, 0);
    return 0;
}
