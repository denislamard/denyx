// kernel/fs/devfs.c : les périphériques vus comme des fichiers
//
//   /dev/console   lire : une ligne du clavier ; écrire : à l'écran. C'est la console
//                  du programme en cours.
//   /dev/console1  et les suivantes : une console précise. On peut écrire sur toutes,
//                  mais ne lire que la sienne.
//   /dev/tty       la même chose que /dev/console, sous son nom habituel
//   /dev/null      lire : rien ; écrire : oublié
//   /dev/zero      lire : des zéros sans fin
//   /dev/full      pareil, mais y écrire échoue : le disque est toujours plein
//   /dev/random    lire : des octets au hasard. /dev/urandom est le même.
//   /dev/stdin     ce que le programme a déjà ouvert sous le numéro 0 ; stdout et stderr :
//                  1 et 2. Ainsi « grep x /dev/stdin » lit un tube.
#include "fs/devfs.h"
#include "console/console.h"
#include "console/line.h"
#include "drivers/keyboard.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/random.h"
#include "lib/string.h"
#include "proc/process.h"
#include "sync/mutex.h"

#define MAX_DEVICES 64
#define PART        256
#define PARTS_PER_DRAW 8

static struct {
    char name[16];
    struct node *node;              // 0 = place libre
} devices[MAX_DEVICES];
static struct mutex lock;           // protège la liste

// ── La console ──
static struct node consoles[CONSOLE_COUNT + 1];     // la n° 0 est /dev/console

static int console_of(const struct node *n)
{
    return n == consoles ? console_current() : (int)(n - consoles) - 1;
}

static int64_t console_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    static struct reading {
        struct spinlock lock;       // protège `busy` : un seul lecteur à la fois. Pas un
        struct thread_queue waiting;        // mutex, car un programme qui attend son
        int busy;                           // tour doit pouvoir être arrêté.
        char line[256];
        uint64_t length, next;      // la fin d'une ligne attend la prochaine lecture
    } all[CONSOLE_COUNT];
    struct reading *r = &all[console_current()];
    (void)offset;
    if (console_of(n) != console_current())
        return ERROR_INVALID;
    for (;;) {
        // En arrière-plan, le programme est suspendu ici jusqu'à ce qu'il revienne
        int64_t error = process_wait_foreground();
        uint64_t flags = spin_lock(&r->lock);
        while (r->busy && !error)
            error = wait_or_interrupt(&r->waiting, &r->lock);
        if (!error)
            r->busy = 1;
        spin_unlock(&r->lock, flags);
        if (error)
            return error;

        int result = LINE_READ;
        if (!process_in_foreground())
            result = LINE_NOT_OURS;
        else if (r->next == r->length) {
            r->next = r->length = 0;
            result = read_line(r->line, sizeof(r->line) - 1);
            if (result == LINE_READ) {      // sinon rien : c'est la fin
                r->length = string_length(r->line);
                r->line[r->length++] = '\n';
            }
        }
        if (result == LINE_READ) {
            if (count > r->length - r->next)
                count = r->length - r->next;
            memcpy(buffer, r->line + r->next, count);
            r->next += count;
        }
        flags = spin_lock(&r->lock);
        r->busy = 0;
        wake_one(&r->waiting);
        spin_unlock(&r->lock, flags);
        if (result != LINE_NOT_OURS)
            return result == LINE_READ ? (int64_t)count
                 : result == LINE_END ? 0 : ERROR_INTERRUPTED;
    }
}

static int64_t console_write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    (void)offset;
    // Par petits morceaux : les interruptions sont coupées pendant l'affichage. Le
    // dessin est le plus long : un seul suffit pour plusieurs morceaux.
    const char *bytes = buffer;
    int console = console_of(n);
    for (uint64_t done = 0; done < count; done += PART) {
        int last = count - done <= PART;
        kprint_bytes(console, bytes + done, last ? count - done : PART,
                     last || done / PART % PARTS_PER_DRAW == PARTS_PER_DRAW - 1);
    }
    return (int64_t)count;
}

// Pour SYS_POLL : une touche attend-elle ce programme ? Écrire ne fait jamais attendre.
static int console_poll(struct node *n)
{
    int ours = console_of(n) == console_current() && process_in_foreground();
    return POLL_WRITE | (ours && keyboard_has_character() ? POLL_READ : 0);
}

// ── null et zero ──
static int64_t null_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    (void)n;
    (void)buffer;
    (void)offset;
    (void)count;
    return 0;
}

static int64_t null_write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    (void)n;
    (void)buffer;
    (void)offset;
    return (int64_t)count;
}

static int64_t zero_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    (void)n;
    (void)offset;
    memset(buffer, 0, count);
    return (int64_t)count;
}

static int64_t full_write(struct node *n, const void *buffer, uint64_t offset, uint64_t count)
{
    (void)n;
    (void)buffer;
    (void)offset;
    return count ? ERROR_NO_SPACE : 0;
}

static int64_t random_read(struct node *n, void *buffer, uint64_t offset, uint64_t count)
{
    (void)n;
    (void)offset;
    random_fill(buffer, count);
    return (int64_t)count;
}

// file_open les reconnaît, et ne s'en sert pas vraiment
static struct node standard[3];

int devfs_descriptor(const struct node *n)
{
    for (int i = 0; i < 3; i++)
        if (n == &standard[i])
            return i;
    return -1;
}

// ── Le dossier /dev ──
static int find_device(const char *name)        // avec le verrou
{
    for (int i = 0; i < MAX_DEVICES; i++)
        if (devices[i].node && string_equal(devices[i].name, name))
            return i;
    return -1;
}

static int find(struct node *directory, const char *name, struct node **found)
{
    (void)directory;
    mutex_lock(&lock);
    int i = find_device(name);
    if (i >= 0) {
        *found = devices[i].node;
        node_get(*found);
    }
    mutex_unlock(&lock);
    return i >= 0 ? 0 : ERROR_NOT_FOUND;
}

static int list(struct node *directory, uint64_t position, struct directory_entry *e)
{
    (void)directory;
    int ok = 0;
    mutex_lock(&lock);
    for (int i = 0; i < MAX_DEVICES && !ok; i++)
        if (devices[i].node && position-- == 0) {
            memcpy(e->name, devices[i].name, sizeof(devices[i].name));
            e->type = devices[i].node->type;
            e->size = devices[i].node->size;
            ok = 1;
        }
    mutex_unlock(&lock);
    return ok;
}

int devfs_add(const char *name, struct node *device)
{
    size_t length = string_length(name);
    if (length >= sizeof(devices[0].name))
        return ERROR_NAME_TOO_LONG;
    mutex_lock(&lock);
    int error = find_device(name) >= 0 ? ERROR_EXISTS : ERROR_BUSY;
    for (int i = 0; i < MAX_DEVICES && error == ERROR_BUSY; i++)
        if (!devices[i].node) {
            memcpy(devices[i].name, name, length + 1);
            node_get(device);
            devices[i].node = device;
            error = 0;
        }
    mutex_unlock(&lock);
    return error;
}

void devfs_remove(const char *name)
{
    struct node *n = 0;
    mutex_lock(&lock);
    int i = find_device(name);
    if (i >= 0) {
        n = devices[i].node;
        devices[i].node = 0;
    }
    mutex_unlock(&lock);
    if (n)
        node_put(n);
}

int devfs_is_console(const struct node *n)
{
    return n->operations->read == console_read && console_of(n) == console_current();
}

// Les droits d'un périphérique sont dans son nœud, perdus à l'extinction. login donne
// ainsi une console à qui vient de s'y présenter.
static int change(struct node *n, const struct file_info *info, int what)
{
    if (what & CHANGE_MODE)
        n->mode = info->mode;
    if (what & CHANGE_OWNER) {
        n->uid = info->uid;
        n->gid = info->gid;
    }
    return 0;
}

struct node *devfs_init(void)
{
    static const struct node_operations root_operations = { .find = find, .list = list };
    static const struct node_operations
        console_operations = { .read = console_read, .write = console_write, .change = change,
                               .poll = console_poll },
        null_operations = { .read = null_read, .write = null_write },
        zero_operations = { .read = zero_read, .write = null_write },
        full_operations = { .read = zero_read, .write = full_write },
        random_operations = { .read = random_read, .write = null_write };
    static struct node root = { .operations = &root_operations, .type = NODE_DIRECTORY,
                                .references = 1 };
    static const struct {
        const char *name;
        const struct node_operations *operations;
    } others[] = {
        { "null", &null_operations }, { "zero", &zero_operations }, { "full", &full_operations },
        { "random", &random_operations }, { "urandom", &random_operations },
    };
    #define OTHERS (sizeof(others) / sizeof(others[0]))
    static struct node nodes[OTHERS];
    for (int i = 0; i <= CONSOLE_COUNT; i++) {
        char name[16];
        consoles[i] = (struct node){ .operations = &console_operations, .type = NODE_DEVICE,
                                     .references = 1, .mode = i ? 0600 : 0666 };
        format_text(name, sizeof(name), i ? "console%d" : "console", i);
        devfs_add(name, &consoles[i]);
    }
    devfs_add("tty", &consoles[0]);
    for (unsigned i = 0; i < OTHERS; i++) {
        nodes[i] = (struct node){ .operations = others[i].operations, .type = NODE_DEVICE,
                                  .references = 1, .mode = 0666 };
        devfs_add(others[i].name, &nodes[i]);
    }
    static const char *const names[] = { "stdin", "stdout", "stderr" };
    for (int i = 0; i < 3; i++) {
        standard[i] = (struct node){ .operations = &null_operations, .type = NODE_DEVICE,
                                     .references = 1, .mode = 0666 };
        devfs_add(names[i], &standard[i]);
    }
    return &root;
}
