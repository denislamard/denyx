// kernel/fs/tmpfs.c : des fichiers en mémoire
//
// Un dossier est une liste d'entrées, un fichier est un bloc de mémoire qu'on
// agrandit au besoin. Le dossier compte comme un utilisateur de ce qu'il
// contient : un fichier effacé mais encore ouvert reste donc lisible, et sa
// mémoire est rendue quand le dernier s'en sépare.
#include "fs/tmpfs.h"
#include "drivers/rtc.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "sync/mutex.h"

#define MAX_FILE_SIZE (1ull << 30)

struct entry {
    struct entry *next;
    struct file_node *node;
    char name[];
};

struct file_node {
    struct node node;               // doit rester en premier : voir own()
    struct entry *entries;          // un dossier
    uint8_t *content;               // un fichier
    uint64_t capacity;              // 0 = contenu emprunté, à ne pas modifier
    uint32_t number, modify_time, change_time;
    uint32_t links;                 // combien de noms il a
    int removed;                    // dossier effacé : on n'y crée plus rien
};

static struct mutex lock;           // protège tous les tmpfs
static const struct node_operations operations;

static struct file_node *own(struct node *n)
{
    return (struct file_node *)n;
}

static struct file_node *new_node(const struct new_file *new)
{
    struct file_node *n = kmalloc(sizeof(*n));
    if (n) {
        memset(n, 0, sizeof(*n));
        n->node.operations = &operations;
        n->node.type = new->type;
        n->node.mode = new->mode;
        n->node.uid = new->uid;
        n->node.gid = new->gid;
        n->links = 1;
        n->node.references = 1;
        static uint32_t last_number;
        n->number = __atomic_add_fetch(&last_number, 1, __ATOMIC_RELAXED);
        n->modify_time = n->change_time = time_now();
    }
    return n;
}

struct node *tmpfs_new(uint32_t mode)
{
    struct file_node *n = new_node(&(struct new_file){ .type = NODE_DIRECTORY, .mode = mode });
    return n ? &n->node : 0;
}

static void free_content(struct file_node *n)
{
    if (n->capacity)
        kfree(n->content);
    n->content = 0;
    n->capacity = 0;
}

static void release(struct node *n)
{
    free_content(own(n));
    kfree(n);
}

// ── Les fichiers ──
static int64_t read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    mutex_lock(&lock);
    if (offset >= n->size)
        count = 0;
    else if (count > n->size - offset)
        count = n->size - offset;
    memcpy(buffer, own(n)->content + offset, count);
    mutex_unlock(&lock);
    return (int64_t)count;
}

// Assure la place pour `size` octets, en doublant pour ne pas recopier souvent
static int grow(struct file_node *n, uint64_t size)
{
    if (size <= n->capacity)
        return 1;
    uint64_t capacity = n->node.size * 2 > size ? n->node.size * 2 : size;
    if (capacity < 64)
        capacity = 64;
    // Ne pas prendre les dernières pages, dont le noyau a besoin
    if (capacity / PAGE_SIZE + PMM_RESERVE > pmm_free_pages())
        return 0;
    uint8_t *content = kmalloc(capacity);
    if (!content)
        return 0;
    memcpy(content, n->content, n->node.size);
    free_content(n);
    n->content = content;
    n->capacity = capacity;
    return 1;
}

static int64_t write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    mutex_lock(&lock);
    if (offset == AT_END)
        offset = n->size;
    if (offset > MAX_FILE_SIZE || count > MAX_FILE_SIZE - offset) {
        mutex_unlock(&lock);
        return ERROR_INVALID;
    }
    int64_t result = ERROR_NO_MEMORY;
    uint64_t end = offset + count;
    if (count == 0)
        result = 0;
    else if (grow(own(n), end)) {
        if (offset > n->size)               // un trou se lit comme des zéros
            memset(own(n)->content + n->size, 0, offset - n->size);
        memcpy(own(n)->content + offset, buffer, count);
        if (end > n->size)
            n->size = end;
        own(n)->modify_time = own(n)->change_time = time_now();
        result = (int64_t)count;
    }
    mutex_unlock(&lock);
    return result;
}

static int truncate(struct node *n)
{
    mutex_lock(&lock);
    free_content(own(n));
    n->size = 0;
    own(n)->modify_time = own(n)->change_time = time_now();
    mutex_unlock(&lock);
    return 0;
}

// ── Les dossiers ──

// L'endroit de la liste où se trouve ce nom, ou la fin de la liste
static struct entry **place_of(struct node *directory, const char *name)
{
    struct entry **p = &own(directory)->entries;
    while (*p && !string_equal((*p)->name, name))
        p = &(*p)->next;
    return p;
}

static int find(struct node *directory, const char *name, struct node **found)
{
    mutex_lock(&lock);
    struct entry *e = *place_of(directory, name);
    if (e) {
        *found = &e->node->node;
        node_get(*found);
    }
    mutex_unlock(&lock);
    return e ? 0 : ERROR_NOT_FOUND;
}

static int create(struct node *directory, const char *name, const struct new_file *new,
                  struct node **created)
{
    if (new->type != NODE_FILE && new->type != NODE_DIRECTORY)
        return ERROR_INVALID;
    size_t length = string_length(name);
    struct entry *e = kmalloc(sizeof(*e) + length + 1);
    struct file_node *n = new_node(new);
    if (!e || !n) {
        kfree(e);
        kfree(n);
        return ERROR_NO_MEMORY;
    }
    mutex_lock(&lock);
    struct entry **place = place_of(directory, name);
    int error = *place ? ERROR_EXISTS : own(directory)->removed ? ERROR_NOT_FOUND : 0;
    if (!error) {
        e->next = 0;
        e->node = n;
        memcpy(e->name, name, length + 1);
        *place = e;
        own(directory)->modify_time = own(directory)->change_time = time_now();
        node_get(&n->node);                 // un pour le dossier, un pour l'appelant
        *created = &n->node;
    }
    mutex_unlock(&lock);
    if (error) {
        kfree(e);
        kfree(n);
    }
    return error;
}

static int link(struct node *directory, const char *name, struct node *n)
{
    size_t length = string_length(name);
    struct entry *e = kmalloc(sizeof(*e) + length + 1);
    if (!e)
        return ERROR_NO_MEMORY;
    mutex_lock(&lock);
    struct entry **place = place_of(directory, name);
    int error = *place ? ERROR_EXISTS
              : own(directory)->removed || !own(n)->links ? ERROR_NOT_FOUND : 0;
    if (!error) {
        e->next = 0;
        e->node = own(n);
        memcpy(e->name, name, length + 1);
        *place = e;
        own(n)->links++;
        own(n)->change_time = own(directory)->modify_time = own(directory)->change_time = time_now();
        node_get(n);
    }
    mutex_unlock(&lock);
    if (error)
        kfree(e);
    return error;
}

static int remove(struct node *directory, const char *name)
{
    mutex_lock(&lock);
    struct entry **place = place_of(directory, name), *e = *place;
    int error = !e ? ERROR_NOT_FOUND : e->node->entries ? ERROR_NOT_EMPTY : 0;
    if (!error) {
        *place = e->next;
        e->node->links--;
        e->node->removed = 1;
        own(directory)->modify_time = own(directory)->change_time = time_now();
    }
    mutex_unlock(&lock);
    if (!error) {
        node_put(&e->node->node);
        kfree(e);
    }
    return error;
}

static int list(struct node *directory, uint64_t position, struct directory_entry *out)
{
    mutex_lock(&lock);
    struct entry *e = own(directory)->entries;
    while (e && position--)
        e = e->next;
    if (e) {
        memcpy(out->name, e->name, string_length(e->name) + 1);
        out->type = e->node->node.type;
        out->size = e->node->node.size;
    }
    mutex_unlock(&lock);
    return e != 0;
}

static int rename(struct node *directory, const char *name, struct node *target_directory,
                  const char *target)
{
    size_t length = string_length(target);
    struct entry *new = kmalloc(sizeof(*new) + length + 1), *old = 0;
    if (!new)
        return ERROR_NO_MEMORY;
    mutex_lock(&lock);
    struct entry **from = place_of(directory, name), *e = *from;
    struct entry **to = place_of(target_directory, target);
    int is_directory = e && e->node->node.type == NODE_DIRECTORY;
    int error = !e || own(target_directory)->removed ? ERROR_NOT_FOUND : 0;
    if (!error && *to && (*to)->node != e->node) {
        int over_directory = (*to)->node->node.type == NODE_DIRECTORY;
        error = is_directory != over_directory
              ? (over_directory ? ERROR_IS_DIRECTORY : ERROR_NOT_DIRECTORY)
              : (*to)->node->entries ? ERROR_NOT_EMPTY : 0;
    }
    if (error || (*to && (*to)->node == e->node)) {     // sur lui-même : rien à faire
        mutex_unlock(&lock);
        kfree(new);
        return error;
    }
    if (*to) {
        old = *to;
        *to = old->next;
        old->node->links--;
        old->node->removed = 1;
    }
    from = place_of(directory, name);   // c'était peut-être le voisin de `old`
    *from = e->next;
    memcpy(new->name, target, length + 1);
    new->node = e->node;
    new->next = 0;
    *place_of(target_directory, target) = new;
    own(directory)->modify_time = own(directory)->change_time = time_now();
    own(target_directory)->modify_time = own(target_directory)->change_time = time_now();
    new->node->change_time = time_now();
    mutex_unlock(&lock);
    if (old)
        node_put(&old->node->node);
    kfree(old);
    kfree(e);
    return 0;
}

static void info(struct node *n, struct file_info *info)
{
    mutex_lock(&lock);
    info->used = own(n)->capacity;
    info->number = own(n)->number;
    info->mode = n->mode;                   // même s'il vaut 0
    info->links = own(n)->links;
    info->modify_time = own(n)->modify_time;
    info->change_time = own(n)->change_time;
    mutex_unlock(&lock);
}

static int change(struct node *n, const struct file_info *info, int what)
{
    mutex_lock(&lock);
    if (what & CHANGE_TIME)
        own(n)->modify_time = info->modify_time;
    if (what & CHANGE_MODE)
        n->mode = info->mode;
    if (what & CHANGE_OWNER) {
        n->uid = info->uid;
        n->gid = info->gid;
    }
    own(n)->change_time = time_now();
    mutex_unlock(&lock);
    return 0;
}

static const struct node_operations operations = {
    .read = read, .write = write, .truncate = truncate, .find = find,
    .create = create, .remove = remove, .list = list, .release = release,
    .rename = rename, .info = info, .change = change, .link = link,
};
