// kernel/fs/vfs.c : suivre les chemins, d'un système de fichiers à l'autre
#include "fs/rights.h"
#include "lib/string.h"
#include "proc/identity.h"
#include "sync/mutex.h"
#include "sync/spinlock.h"

#define MAX_MOUNTS 32               // une clé rebranchée en prend un de plus
#define MAX_DEPTH  32               // dossiers emboîtés

static struct {
    char path[64];
    const char *name;
    struct node *covered;           // le dossier recouvert, 0 pour « / »
    struct node *root;
} mounts[MAX_MOUNTS];
static int mount_count;             // on ne démonte jamais : il ne fait que monter
static struct spinlock lock;        // protège l'ajout

void node_get(struct node *n)
{
    __atomic_fetch_add(&n->references, 1, __ATOMIC_RELAXED);
}

void node_put(struct node *n)
{
    if (__atomic_sub_fetch(&n->references, 1, __ATOMIC_ACQ_REL) == 0
        && n->operations->release)
        n->operations->release(n);
}

// Si un système de fichiers est installé sur ce dossier, passe dans sa racine
static struct node *cross_mount(struct node *n)
{
    int count = __atomic_load_n(&mount_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < count; i++)
        if (mounts[i].covered == n) {
            node_get(mounts[i].root);
            node_put(n);
            return cross_mount(mounts[i].root);
        }
    return n;
}

static int is_mount_point(const struct node *n)
{
    int count = __atomic_load_n(&mount_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < count; i++)
        if (mounts[i].covered == n || mounts[i].root == n)
            return 1;
    return 0;
}

// Copie le prochain nom du chemin et renvoie la suite, ou 0 s'il est trop long.
// Le nom est vide quand le chemin est fini.
static const char *next_name(const char *path, char name[NAME_SIZE])
{
    int n = 0;
    while (*path == '/')
        path++;
    for (; *path && *path != '/'; path++) {
        if (n == NAME_SIZE - 1)
            return 0;
        name[n++] = *path;
    }
    name[n] = 0;
    while (*path == '/')
        path++;
    return path;
}

static int find_in(struct node *directory, const char *name, struct node **found)
{
    if (directory->type != NODE_DIRECTORY)
        return ERROR_NOT_DIRECTORY;
    int error = rights_check(directory, RIGHT_EXECUTE);
    return error ? error : directory->operations->find(directory, name, found);
}

// Suit le chemin depuis « / ». Avec `last`, s'arrête au dossier qui contient le
// dernier nom, et y copie ce nom. Échoue si le chemin final passe par `outside`.
static int walk(const char *path, char last[NAME_SIZE], const struct node *outside,
                struct node **found)
{
    // Les dossiers traversés, pour revenir en arrière avec « .. »
    struct node *trail[MAX_DEPTH];
    int depth = 0, error = 0;
    char name[NAME_SIZE];

    if (!__atomic_load_n(&mount_count, __ATOMIC_ACQUIRE))
        return ERROR_NOT_FOUND;
    node_get(mounts[0].root);
    trail[0] = mounts[0].root;
    for (;;) {
        path = next_name(path, name);
        if (!path) {
            error = ERROR_NAME_TOO_LONG;
            break;
        }
        int special = string_equal(name, ".") || string_equal(name, "..");
        if (last && !*path) {
            if (!name[0] || special)        // « / », « a/.. » : pas de nom
                error = ERROR_INVALID;
            for (int i = 0; i < NAME_SIZE; i++)
                last[i] = name[i];
            break;
        }
        if (!name[0])
            break;
        if (special) {
            if (trail[depth]->type != NODE_DIRECTORY) {
                error = ERROR_NOT_DIRECTORY;
                break;
            }
            if (name[1] && depth > 0)       // au-dessus de « / », il y a « / »
                node_put(trail[depth--]);
            continue;
        }
        if (depth == MAX_DEPTH - 1) {
            error = ERROR_NAME_TOO_LONG;
            break;
        }
        struct node *next;
        error = find_in(trail[depth], name, &next);
        if (error)
            break;
        trail[++depth] = cross_mount(next);
    }
    if (!error && last && trail[depth]->type != NODE_DIRECTORY)
        error = ERROR_NOT_DIRECTORY;
    for (int i = 0; i <= depth && !error; i++)
        if (trail[i] == outside)
            error = ERROR_INVALID;
    if (!error)
        *found = trail[depth--];
    while (depth >= 0)
        node_put(trail[depth--]);
    return error;
}

int vfs_find(const char *path, struct node **found)
{
    return walk(path, 0, 0, found);
}

int vfs_create(const char *path, enum node_type type, struct node **created)
{
    return vfs_create_mode(path, type, type == NODE_DIRECTORY ? 0777 : 0666, created);
}

// mode : les droits demandés (0644...), dont umask enlève encore une partie
int vfs_create_mode(const char *path, enum node_type type, uint32_t mode, struct node **created)
{
    char name[NAME_SIZE];
    struct node *directory;
    int error = walk(path, name, 0, &directory);
    if (error)
        return error;
    const struct identity *me = identity_current();
    struct new_file new = { type, mode & 07777 & ~me->umask, me->uid, me->gid };
    struct file_info parent;
    vfs_node_info(directory, &parent);
    if (parent.mode & MODE_SET_GROUP) {         // dossier commun à un groupe
        new.gid = parent.gid;
        new.mode |= type == NODE_DIRECTORY ? MODE_SET_GROUP : 0;
    }
    // Qui existe déjà le dit, même si on n'a pas le droit de créer
    struct node *already;
    if (find_in(directory, name, &already) == 0) {
        node_put(already);
        error = ERROR_EXISTS;
    } else if (!directory->operations->create)
        error = ERROR_READ_ONLY;
    else
        error = rights_check(directory, RIGHT_WRITE | RIGHT_EXECUTE);
    if (!error)
        error = directory->operations->create(directory, name, &new, created);
    node_put(directory);
    return error;
}

int vfs_remove(const char *path)
{
    char name[NAME_SIZE];
    struct node *directory, *n;
    int error = walk(path, name, 0, &directory);
    if (error)
        return error;
    error = find_in(directory, name, &n);
    if (!error) {
        error = is_mount_point(n) ? ERROR_BUSY
              : !directory->operations->remove ? ERROR_READ_ONLY
              : rights_check_remove(directory, n);
        if (!error)
            error = directory->operations->remove(directory, name);
        node_put(n);
    }
    node_put(directory);
    return error;
}

int vfs_rename(const char *from, const char *to)
{
    static struct mutex renaming;       // sinon « mv a b/c » et « mv b a/d » pourraient
    char name[NAME_SIZE], target[NAME_SIZE];    // former une boucle loin de « / »
    struct node *directory, *target_directory = 0, *moved = 0, *replaced = 0;
    mutex_lock(&renaming);
    int error = walk(from, name, 0, &directory);
    if (error) {
        mutex_unlock(&renaming);
        return error;
    }
    error = find_in(directory, name, &moved);
    // Un dossier ne peut pas aller dans lui-même
    if (!error)
        error = walk(to, target, moved, &target_directory);
    if (!error && find_in(target_directory, target, &replaced) == 0 && is_mount_point(replaced))
        error = ERROR_BUSY;
    if (!error)
        error = is_mount_point(moved) ? ERROR_BUSY
              : directory->operations != target_directory->operations ? ERROR_OTHER_DISK
              : !directory->operations->rename ? ERROR_READ_ONLY
              : rights_check_remove(directory, moved);
    if (!error)
        error = replaced ? rights_check_remove(target_directory, replaced)
                         : rights_check(target_directory, RIGHT_WRITE | RIGHT_EXECUTE);
    // Un dossier qui change de place change aussi : son « .. » n'est plus le même
    if (!error && moved->type == NODE_DIRECTORY && directory != target_directory)
        error = rights_check(moved, RIGHT_WRITE);
    if (!error)
        error = directory->operations->rename(directory, name, target_directory, target);
    if (replaced)
        node_put(replaced);
    if (moved)
        node_put(moved);
    if (target_directory)
        node_put(target_directory);
    node_put(directory);
    mutex_unlock(&renaming);
    return error;
}

int vfs_link(const char *from, const char *to)
{
    char name[NAME_SIZE];
    struct node *n, *directory;
    int error = vfs_find(from, &n);
    if (error)
        return error;
    // Réservé au propriétaire : sinon, on garderait un vieux programme setuid après sa
    // correction
    error = n->type != NODE_FILE ? ERROR_INVALID : rights_check_owner(n);
    if (!error)
        error = walk(to, name, 0, &directory);
    if (!error) {
        error = directory->operations != n->operations ? ERROR_OTHER_DISK
              : !directory->operations->link ? ERROR_READ_ONLY
              : rights_check(directory, RIGHT_WRITE | RIGHT_EXECUTE);
        if (!error)
            error = directory->operations->link(directory, name, n);
        node_put(directory);
    }
    node_put(n);
    return error;
}

void vfs_node_info(struct node *n, struct file_info *info)
{
    int writable = n->operations->write || n->operations->create;
    *info = (struct file_info){
        .type = n->type, .size = n->size, .links = 1, .uid = n->uid, .gid = n->gid,
        .mode = n->mode ? n->mode
              : (writable ? 0644u : 0444u) | (n->type == NODE_DIRECTORY ? 0111u : 0),
    };
    if (n->operations->info)
        n->operations->info(n, info);
}

int vfs_info(const char *path, struct file_info *info)
{
    struct node *n;
    int error = vfs_find(path, &n);
    if (!error) {
        vfs_node_info(n, info);
        node_put(n);
    }
    return error;
}

int vfs_mount(const char *path, struct node *root, const char *name)
{
    struct node *covered = 0;
    size_t length = string_length(path);
    if (length >= sizeof(mounts[0].path))
        return ERROR_NAME_TOO_LONG;
    if (mount_count > 0) {
        int error = vfs_find(path, &covered);
        if (error == ERROR_NOT_FOUND)
            error = vfs_create(path, NODE_DIRECTORY, &covered);
        if (error)
            return error;
        if (covered->type != NODE_DIRECTORY) {
            node_put(covered);
            return ERROR_NOT_DIRECTORY;
        }
    }
    uint64_t flags = spin_lock(&lock);
    int full = mount_count == MAX_MOUNTS;
    if (!full) {
        for (size_t i = 0; i <= length; i++)
            mounts[mount_count].path[i] = path[i];
        mounts[mount_count].name = name;
        mounts[mount_count].covered = covered;
        mounts[mount_count].root = root;
        __atomic_store_n(&mount_count, mount_count + 1, __ATOMIC_RELEASE);
    }
    spin_unlock(&lock, flags);
    if (full && covered)
        node_put(covered);
    return full ? ERROR_BUSY : 0;
}

int vfs_mount_info(int i, const char **path, const char **name)
{
    if (i >= __atomic_load_n(&mount_count, __ATOMIC_ACQUIRE))
        return 0;
    *path = mounts[i].path;
    *name = mounts[i].name;
    return 1;
}
