// kernel/fs/file.c : les fichiers ouverts
#include "fs/file.h"
#include "fs/devfs.h"
#include "fs/rights.h"
#include "lib/kprintf.h"
#include "mm/heap.h"

#define MAX_COUNT (1ull << 30)      // au plus 1 Go à la fois

struct file_table kernel_files;

static void file_put(struct open_file *f)
{
    if (__atomic_sub_fetch(&f->references, 1, __ATOMIC_ACQ_REL) == 0) {
        node_put(f->node);
        kfree(f);
    }
}

// Le fichier derrière un descripteur, ou 0. À rendre avec file_put : un autre
// thread peut fermer le descripteur pendant qu'on s'en sert.
static struct open_file *file_get(struct file_table *t, int fd)
{
    if (fd < 0 || fd >= MAX_OPEN_FILES)
        return 0;
    uint64_t flags = spin_lock(&t->lock);
    struct open_file *f = t->files[fd];
    if (f)
        __atomic_fetch_add(&f->references, 1, __ATOMIC_RELAXED);
    spin_unlock(&t->lock, flags);
    return f;
}

static int can_write(int flags)
{
    return (flags & 3) != OPEN_READ;
}

// Le range au premier numéro libre, ou le rend
static int file_place(struct file_table *t, struct open_file *f)
{
    uint64_t saved = spin_lock(&t->lock);
    int fd = 0;
    while (fd < MAX_OPEN_FILES && t->files[fd])
        fd++;
    if (fd < MAX_OPEN_FILES)
        t->files[fd] = f;
    spin_unlock(&t->lock, saved);
    if (fd == MAX_OPEN_FILES) {
        file_put(f);
        return ERROR_TOO_MANY_FILES;
    }
    return fd;
}

static int file_copy(struct file_table *t, int fd)
{
    struct open_file *f = file_get(t, fd);
    return f ? file_place(t, f) : ERROR_BAD_FD;
}

int file_add(struct file_table *t, struct node *n, int flags)
{
    struct open_file *f = kmalloc(sizeof(*f));
    if (!f) {
        node_put(n);
        return ERROR_NO_MEMORY;
    }
    *f = (struct open_file){ .node = n, .flags = flags, .references = 1 };
    return file_place(t, f);
}

// Celui qu'on vient de créer est à nous, quels que soient ses droits
static int find_or_create(const char *path, int flags, uint32_t mode, struct node **n,
                          int *created)
{
    int error = vfs_find(path, n);
    if (error == ERROR_NOT_FOUND && flags & OPEN_CREATE) {
        error = vfs_create_mode(path, NODE_FILE, mode, n);
        *created = !error;
        if (error == ERROR_EXISTS && !(flags & OPEN_NEW))              // un autre vient de le créer
            error = vfs_find(path, n);
    }
    return error;
}

// Un programme setuid dont on change le contenu ne doit plus l'être
static int forget_set_user(struct node *n)
{
    struct file_info info;
    vfs_node_info(n, &info);
    if (n->type != NODE_FILE || !(info.mode & (MODE_SET_USER | MODE_SET_GROUP))
        || !n->operations->change)
        return 0;
    info.mode &= 01777;
    return n->operations->change(n, &info, CHANGE_MODE);
}

int file_open(struct file_table *t, const char *path, int flags)
{
    return file_open_mode(t, path, flags, 0666);
}

// mode : les droits d'un fichier créé (0644...), dont umask enlève encore une partie
int file_open_mode(struct file_table *t, const char *path, int flags, uint32_t mode)
{
    struct node *n;
    if ((flags & 3) == 3)
        return ERROR_INVALID;
    int created = 0, error = find_or_create(path, flags, mode, &n, &created);
    if (error)
        return error;
    if (flags & OPEN_NEW && flags & OPEN_CREATE && !created) {
        node_put(n);
        return ERROR_EXISTS;
    }
    int same = devfs_descriptor(n);     // /dev/stdin et les deux autres
    if (same >= 0) {
        node_put(n);
        return file_copy(t, same);
    }
    if (!created)
        error = rights_check(n, (flags & 3) == OPEN_READ ? RIGHT_READ
                             : (flags & 3) == OPEN_WRITE ? RIGHT_WRITE : RIGHT_READ | RIGHT_WRITE);
    if (can_write(flags)) {
        if (n->type == NODE_DIRECTORY)
            error = ERROR_IS_DIRECTORY;
        else if (!n->operations->write)
            error = ERROR_READ_ONLY;
        else if (!error)
            error = forget_set_user(n);
        if (!error && flags & OPEN_TRUNCATE && n->operations->truncate)
            error = n->operations->truncate(n);
    }
    if (error) {
        node_put(n);
        return error;
    }
    return file_add(t, n, flags);
}

int file_close(struct file_table *t, int fd)
{
    if (fd < 0 || fd >= MAX_OPEN_FILES)
        return ERROR_BAD_FD;
    uint64_t flags = spin_lock(&t->lock);
    struct open_file *f = t->files[fd];
    t->files[fd] = 0;
    spin_unlock(&t->lock, flags);
    if (!f)
        return ERROR_BAD_FD;
    file_put(f);
    return 0;
}

int file_node(struct file_table *t, int fd, struct node **n, int *flags)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    node_get(*n = f->node);
    *flags = f->flags;
    file_put(f);
    return 0;
}

int file_type(struct file_table *t, int fd)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    int type = f->node->type;
    file_put(f);
    return type;
}

int file_is_console(struct file_table *t, int fd)
{
    struct open_file *f = file_get(t, fd);
    int yes = f && devfs_is_console(f->node);
    if (f)
        file_put(f);
    return yes;
}

int file_duplicate(struct file_table *t, int from, int to)
{
    if (to < 0 || to >= MAX_OPEN_FILES)
        return ERROR_BAD_FD;
    struct open_file *f = file_get(t, from);
    if (!f)
        return ERROR_BAD_FD;
    uint64_t flags = spin_lock(&t->lock);
    struct open_file *old = t->files[to];
    t->files[to] = f;
    spin_unlock(&t->lock, flags);
    if (old)
        file_put(old);
    return to;
}

void file_share_all(struct file_table *from, struct file_table *to)
{
    for (int fd = 0; fd < MAX_OPEN_FILES; fd++)
        to->files[fd] = file_get(from, fd);
}

void file_close_all(struct file_table *t)
{
    for (int fd = 0; fd < MAX_OPEN_FILES; fd++)
        file_close(t, fd);
}

int file_describe(struct file_table *t, char *text, int size)
{
    static const char *const types[] = {
        [NODE_FILE] = "file", [NODE_DIRECTORY] = "directory", [NODE_DEVICE] = "device",
        [NODE_PIPE] = "pipe", [NODE_SOCKET] = "socket",
    };
    static const char *const ways[] = { "read", "write", "read and write", "read and write" };
    int n = 0;
    uint64_t flags = spin_lock(&t->lock);
    for (int fd = 0; fd < MAX_OPEN_FILES && n < size - 1; fd++) {
        const struct open_file *f = t->files[fd];
        if (f)
            n += format_text(text + n, size - n, "%2d  %-9s  %-14s  position %lu\n", fd,
                             types[f->node->type], ways[f->flags & 3], f->position);
    }
    spin_unlock(&t->lock, flags);
    return n;
}

// Un périphérique peut faire attendre longtemps (le clavier) : on ne garde pas
// le verrou de la position, qui ne lui sert pas
static int64_t transfer(struct open_file *f, void *buffer, uint64_t count, int writing)
{
    const struct node_operations *o = f->node->operations;
    int locked = f->node->type == NODE_FILE || f->node->size;
    if (count > MAX_COUNT)
        count = MAX_COUNT;
    if (locked)
        mutex_lock(&f->lock);
    int append = writing && f->flags & OPEN_APPEND;
    int64_t n = writing ? o->write(f->node, buffer, append ? AT_END : f->position, count)
                        : o->read(f->node, buffer, f->position, count);
    if (append)
        f->position = f->node->size;
    else if (n > 0 && locked)
        f->position += (uint64_t)n;
    if (locked)
        mutex_unlock(&f->lock);
    return n;
}

int64_t file_read(struct file_table *t, int fd, void *buffer, uint64_t count)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    int64_t n = (f->flags & 3) == OPEN_WRITE ? ERROR_BAD_FD
              : f->node->type == NODE_DIRECTORY ? ERROR_IS_DIRECTORY
              : !f->node->operations->read ? ERROR_INVALID
              : transfer(f, buffer, count, 0);
    file_put(f);
    return n;
}

int64_t file_write(struct file_table *t, int fd, const void *buffer, uint64_t count)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    int64_t n = can_write(f->flags) ? transfer(f, (void *)buffer, count, 1) : ERROR_BAD_FD;
    file_put(f);
    return n;
}

int64_t file_seek(struct file_table *t, int fd, int64_t offset, int from)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    if (f->node->type == NODE_PIPE || f->node->type == NODE_SOCKET) {
        file_put(f);
        return ERROR_NOT_SEEKABLE;
    }
    mutex_lock(&f->lock);
    int64_t base = from == SEEK_FROM_HERE ? (int64_t)f->position
                 : from == SEEK_FROM_END ? (int64_t)f->node->size : 0, result;
    if (from < SEEK_FROM_START || from > SEEK_FROM_END
        || __builtin_add_overflow(base, offset, &result) || result < 0)
        result = ERROR_INVALID;
    else
        f->position = (uint64_t)result;
    mutex_unlock(&f->lock);
    file_put(f);
    return result;
}

int file_list(struct file_table *t, int fd, struct directory_entry *e)
{
    struct open_file *f = file_get(t, fd);
    if (!f)
        return ERROR_BAD_FD;
    int n = ERROR_NOT_DIRECTORY;
    if (f->node->type == NODE_DIRECTORY) {
        mutex_lock(&f->lock);
        n = f->node->operations->list(f->node, f->position, e);
        if (n > 0)
            f->position++;
        mutex_unlock(&f->lock);
    }
    file_put(f);
    return n;
}
