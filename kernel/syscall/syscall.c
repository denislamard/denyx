// kernel/syscall/syscall.c : ce que les programmes peuvent demander au noyau
//
// Chaque demande est une petite fonction, rangée dans un tableau à son numéro. Les
// arguments viennent du programme : toute adresse passe par user_read ou
// user_write, et toute autre valeur est vérifiée avant de servir.
#include "arch/x86_64/cpu.h"
#include "acpi/power.h"
#include "console/console.h"
#include "drivers/clock.h"
#include "drivers/keyboard.h"
#include "drivers/rtc.h"
#include "fs/ext2.h"
#include "fs/poll.h"
#include "fs/rights.h"
#include "init/prompt.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "net/socket.h"
#include "net/wifi.h"
#include "proc/pipe.h"
#include "proc/process.h"

#define CHUNK 32768ull              // copié à la fois entre un fichier et un programme

typedef int64_t (*handler)(struct interrupt_frame *f);

static struct file_table *files(void)
{
    return &process_current()->files;
}

// ── Les chemins ──

// Copie un chemin du programme, complété par son dossier s'il est relatif
static int read_path(uint64_t address, char path[PATH_SIZE])
{
    char text[PATH_SIZE];
    int64_t length = user_read_text(text, address, sizeof(text));
    if (length < 0)
        return (int)length;
    if (!length)
        return ERROR_NOT_FOUND;
    const char *directory = process_current()->directory;
    size_t start = text[0] == '/' ? 0 : string_length(directory) + 1;
    if (start + (size_t)length >= PATH_SIZE)
        return ERROR_NAME_TOO_LONG;
    if (start) {
        memcpy(path, directory, start - 1);
        path[start - 1] = '/';
    }
    memcpy(path + start, text, (size_t)length + 1);
    return 0;
}

// « /a/./b/../c » devient « /a/c », sur place
static void simplify(char *path)
{
    size_t out = 0;
    for (const char *in = path; *in;) {
        while (*in == '/')
            in++;
        size_t n = 0;
        while (in[n] && in[n] != '/')
            n++;
        if (n == 2 && in[0] == '.' && in[1] == '.')
            while (out > 0 && path[--out] != '/')
                ;
        else if (n > 0 && !(n == 1 && in[0] == '.')) {
            path[out++] = '/';
            for (size_t i = 0; i < n; i++)
                path[out++] = in[i];
        }
        in += n;
    }
    if (!out)
        path[out++] = '/';
    path[out] = 0;
}

// ── Les fichiers ──
static int64_t sys_open(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    int error = read_path(f->rdi, path);
    if (error)
        return error;
    const uint64_t known = 3 | OPEN_CREATE | OPEN_NEW | OPEN_TRUNCATE | OPEN_APPEND;
    if (f->rsi & ~known)
        return ERROR_INVALID;
    return file_open_mode(files(), path, (int)f->rsi, (uint32_t)f->rdx & 07777);
}

static int64_t sys_close(struct interrupt_frame *f)
{
    return file_close(files(), (int)f->rdi);
}

// Attendre plusieurs fichiers à la fois : voir fs/poll.h
static int64_t sys_poll(struct interrupt_frame *f)
{
    struct poll_entry entries[MAX_OPEN_FILES];
    uint64_t count = f->rsi;
    if (count > MAX_OPEN_FILES)
        return ERROR_INVALID;
    int error = user_read(entries, f->rdi, count * sizeof(entries[0]));
    if (error || (error = user_check(f->rdi, count * sizeof(entries[0]), 1)))
        return error;
    int ready = poll_files(files(), entries, (int)count, (int64_t)f->rdx);
    if (ready >= 0 && (error = user_write(f->rdi, entries, count * sizeof(entries[0]))))
        return error;
    return ready;
}

// Une lecture peut rendre moins que demandé : au programme de recommencer
static int64_t sys_read(struct interrupt_frame *f)
{
    uint64_t count = f->rdx < CHUNK ? f->rdx : CHUNK;
    // Avant de lire : des touches tapées ne doivent pas être perdues
    int error = user_check(f->rsi, count, 1);
    if (error)
        return error;
    uint8_t *buffer = kmalloc(count ? count : 1);
    if (!buffer)
        return ERROR_NO_MEMORY;
    int64_t n = file_read(files(), (int)f->rdi, buffer, count);
    if (n > 0 && (error = user_write(f->rsi, buffer, (uint64_t)n)))
        n = error;
    kfree(buffer);
    return n;
}

static int64_t sys_write(struct interrupt_frame *f)
{
    uint64_t left = f->rdx, done = 0;
    if (left >> 62)
        return ERROR_INVALID;
    uint8_t *buffer = kmalloc(left < CHUNK ? left + 1 : CHUNK);
    if (!buffer)
        return ERROR_NO_MEMORY;
    int64_t n = 0;
    do {
        uint64_t count = left < CHUNK ? left : CHUNK;
        n = user_read(buffer, f->rsi + done, count);
        if (!n)
            n = file_write(files(), (int)f->rdi, buffer, count);
        if (n > 0) {
            done += (uint64_t)n;
            left -= (uint64_t)n;
        }
    } while (n > 0 && left > 0 && !thread_current()->interrupted);
    kfree(buffer);
    if (n == ERROR_BROKEN_PIPE)
        process_kill((int)process_current()->pid, SIGNAL_PIPE);
    return done ? (int64_t)done : n;
}

static int64_t sys_seek(struct interrupt_frame *f)
{
    return file_seek(files(), (int)f->rdi, (int64_t)f->rsi, (int)f->rdx);
}

static int64_t sys_type(struct interrupt_frame *f)
{
    return file_type(files(), (int)f->rdi);
}

static int64_t sys_dup2(struct interrupt_frame *f)
{
    return file_duplicate(files(), (int)f->rdi, (int)f->rsi);
}

static int64_t sys_pipe(struct interrupt_frame *f)
{
    int fds[2], error = user_check(f->rdi, sizeof(fds), 1);
    if (!error)
        error = pipe_open(files(), fds);
    return error ? error : user_write(f->rdi, fds, sizeof(fds));
}

static int64_t sys_list(struct interrupt_frame *f)
{
    struct directory_entry e;
    memset(&e, 0, sizeof(e));           // ne pas donner le contenu de notre pile
    int error = user_check(f->rsi, sizeof(e), 1);
    if (error)
        return error;
    int n = file_list(files(), (int)f->rdi, &e);
    return n == 1 && (error = user_write(f->rsi, &e, sizeof(e))) ? error : n;
}

static int64_t sys_info(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct file_info info;
    memset(&info, 0, sizeof(info));
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_info(path, &info);
    return error ? error : user_write(f->rsi, &info, sizeof(info));
}

// Comme SYS_INFO, pour un fichier ouvert
static int64_t sys_file_info(struct interrupt_frame *f)
{
    struct file_info info;
    struct node *n;
    int flags, error = file_node(files(), (int)f->rdi, &n, &flags);
    if (error)
        return error;
    memset(&info, 0, sizeof(info));
    vfs_node_info(n, &info);
    node_put(n);
    return user_write(f->rsi, &info, sizeof(info));
}

static int64_t sys_same(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct node *a, *b;
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_find(path, &a);
    if (error)
        return error;
    error = read_path(f->rsi, path);
    if (!error)
        error = vfs_find(path, &b);
    if (!error)
        node_put(b);
    node_put(a);
    return error ? error : a == b;
}

static int64_t sys_mkdir(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct node *created;
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_create_mode(path, NODE_DIRECTORY, (uint32_t)f->rsi & 07777, &created);
    if (!error)
        node_put(created);
    return error;
}

static int64_t remove_path(uint64_t address, int directory)
{
    char path[PATH_SIZE];
    struct file_info info;
    int error = read_path(address, path);
    if (!error)
        error = vfs_info(path, &info);
    if (!error && (info.type == NODE_DIRECTORY) != directory)
        error = directory ? ERROR_NOT_DIRECTORY : ERROR_IS_DIRECTORY;
    return error ? error : vfs_remove(path);
}

static int64_t sys_rmdir(struct interrupt_frame *f)
{
    return remove_path(f->rdi, 1);
}

static int64_t sys_unlink(struct interrupt_frame *f)
{
    return remove_path(f->rdi, 0);
}

static int64_t sys_rename(struct interrupt_frame *f)
{
    char from[PATH_SIZE], to[PATH_SIZE];
    int error = read_path(f->rdi, from);
    if (!error)
        error = read_path(f->rsi, to);
    return error ? error : vfs_rename(from, to);
}

static int64_t sys_link(struct interrupt_frame *f)
{
    char from[PATH_SIZE], to[PATH_SIZE];
    int error = read_path(f->rdi, from);
    if (!error)
        error = read_path(f->rsi, to);
    return error ? error : vfs_link(from, to);
}

// Ceux-ci changent seulement ce qu'on sait du fichier
enum { SET_TIME, SET_MODE, SET_OWNER, ONLY_CHECK };
static int64_t change_path(struct interrupt_frame *f, int what)
{
    char path[PATH_SIZE];
    struct node *n;
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_find(path, &n);
    if (error)
        return error;
    error = what == SET_TIME ? rights_set_time(n, (uint32_t)f->rsi)
          : what == SET_MODE ? rights_set_mode(n, (uint32_t)f->rsi)
          : what == SET_OWNER ? rights_set_owner(n, (uint32_t)f->rsi, (uint32_t)f->rdx)
          : rights_check(n, f->rsi & 7);
    node_put(n);
    return error;
}

static int64_t sys_set_time(struct interrupt_frame *f) { return change_path(f, SET_TIME); }
static int64_t sys_chmod(struct interrupt_frame *f) { return change_path(f, SET_MODE); }
static int64_t sys_chown(struct interrupt_frame *f) { return change_path(f, SET_OWNER); }
static int64_t sys_access(struct interrupt_frame *f) { return change_path(f, ONLY_CHECK); }

static int64_t sys_disk_info(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct node *n;
    struct disk_info info;
    memset(&info, 0, sizeof(info));
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_find(path, &n);
    if (error)
        return error;
    error = n->operations->disk_info ? n->operations->disk_info(n, &info) : ERROR_INVALID;
    node_put(n);
    return error ? error : user_write(f->rsi, &info, sizeof(info));
}

static int64_t sys_chdir(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct node *n;
    int error = read_path(f->rdi, path);
    if (!error)
        error = vfs_find(path, &n);
    if (error)
        return error;
    error = n->type == NODE_DIRECTORY ? rights_check(n, RIGHT_EXECUTE) : ERROR_NOT_DIRECTORY;
    node_put(n);
    if (error)
        return error;
    simplify(path);
    memcpy(process_current()->directory, path, string_length(path) + 1);
    return 0;
}

static int64_t sys_getcwd(struct interrupt_frame *f)
{
    const char *directory = process_current()->directory;
    size_t size = string_length(directory) + 1;
    if (f->rsi < size)
        return ERROR_NAME_TOO_LONG;
    int error = user_write(f->rdi, directory, size);
    return error ? error : (int64_t)size;
}

static int64_t sys_sync(struct interrupt_frame *f)
{
    (void)f;
    return ext2_sync_all();
}

// ── Les processus ──
static int64_t sys_fork(struct interrupt_frame *f)
{
    return process_fork(f);
}

// Copie un tableau de textes terminé par 0, comme argv
static int read_list(struct arguments *a, uint64_t list, int *count)
{
    for (; list; list += 8, ++*count) {
        uint64_t text;
        int error = user_read(&text, list, 8);
        if (error)
            return error;
        if (!text)
            return 0;
        if (a->size == ARGUMENTS_SIZE)
            return ERROR_TOO_BIG;
        int64_t n = user_read_text(a->text + a->size, text, ARGUMENTS_SIZE - a->size);
        if (n < 0)
            return n == ERROR_NAME_TOO_LONG ? ERROR_TOO_BIG : (int)n;
        a->size += (size_t)n + 1;
    }
    return 0;
}

static int64_t sys_exec(struct interrupt_frame *f)
{
    char path[PATH_SIZE];
    struct arguments a = { .text = kmalloc(ARGUMENTS_SIZE) };
    if (!a.text)
        return ERROR_NO_MEMORY;
    int error = read_path(f->rdi, path);
    if (!error)
        error = read_list(&a, f->rsi, &a.count);
    if (!error)
        error = read_list(&a, f->rdx, &a.environment_count);
    if (!error)
        error = process_exec(f, path, &a);
    kfree(a.text);
    return error;
}

static int64_t sys_exit(struct interrupt_frame *f)
{
    process_exit((int)(f->rdi & 0xFF) << 8);
}

static int64_t sys_wait(struct interrupt_frame *f)
{
    int status, error = f->rsi ? user_check(f->rsi, sizeof(status), 1) : 0;
    if (error)
        return error;
    int pid = process_wait((int)f->rdi, &status, (int)f->rdx);
    if (pid > 0 && f->rsi && (error = user_write(f->rsi, &status, sizeof(status))))
        return error;
    return pid;
}

static int64_t sys_kill(struct interrupt_frame *f)
{
    return process_kill((int)f->rdi, (int)f->rsi);
}

static int64_t sys_signal(struct interrupt_frame *f)
{
    return f->rdi < SIGNAL_COUNT ? signal_set((int)f->rdi, f->rsi, f->rdx) : ERROR_INVALID;
}

static int64_t sys_signal_return(struct interrupt_frame *f)
{
    signal_return(f);
}

static int64_t sys_signal_block(struct interrupt_frame *f)
{
    return signal_block((uint32_t)f->rdi, f->rsi != 0);
}

static int64_t sys_signal_wait(struct interrupt_frame *f)
{
    return signal_wait((uint32_t)f->rdi);
}

static int64_t sys_alarm(struct interrupt_frame *f)
{
    return f->rdi > 0x7FFFFFFF ? ERROR_INVALID : signal_alarm(f->rdi);
}

static int64_t sys_getpid(struct interrupt_frame *f)
{
    (void)f;
    return process_current()->pid;
}

static int64_t sys_getppid(struct interrupt_frame *f)
{
    (void)f;
    return process_parent();
}

static int64_t sys_sleep(struct interrupt_frame *f)
{
    return f->rdi > 0x7FFFFFFF ? ERROR_INVALID : sleep_or_interrupt((uint32_t)f->rdi);
}

static int64_t sys_brk(struct interrupt_frame *f)
{
    return (int64_t)memory_set_heap_end(&process_current()->memory, f->rdi);
}

static int64_t sys_mmap(struct interrupt_frame *f)
{
    struct node *n = 0;
    int flags = 0, error = f->r10 & MAP_ANONYMOUS ? 0 : file_node(files(), (int)f->r8, &n, &flags);
    if (error)
        return error;
    int64_t address = memory_map(&process_current()->memory, f->rdi, f->rsi, (int)f->rdx,
                                 (int)f->r10, n, flags, f->r9);
    if (n)
        node_put(n);
    return address;
}

static int64_t sys_munmap(struct interrupt_frame *f)
{
    return memory_unmap(&process_current()->memory, f->rdi, f->rsi);
}

static int64_t sys_mprotect(struct interrupt_frame *f)
{
    return memory_protect(&process_current()->memory, f->rdi, f->rsi, (int)f->rdx);
}

static int64_t sys_msync(struct interrupt_frame *f)
{
    return memory_sync(&process_current()->memory, f->rdi, f->rsi);
}

static int64_t sys_time(struct interrupt_frame *f)
{
    (void)f;
    return time_now();
}

// ── Les utilisateurs ──
static int64_t sys_getuid(struct interrupt_frame *f) { (void)f; return identity_current()->real_uid; }
static int64_t sys_getgid(struct interrupt_frame *f) { (void)f; return identity_current()->real_gid; }
static int64_t sys_geteuid(struct interrupt_frame *f) { (void)f; return identity_current()->uid; }
static int64_t sys_getegid(struct interrupt_frame *f) { (void)f; return identity_current()->gid; }

static int64_t sys_setuid(struct interrupt_frame *f)
{
    return f->rdi > 0x7FFFFFFF ? ERROR_INVALID : identity_set_user((uint32_t)f->rdi);
}

static int64_t sys_setgid(struct interrupt_frame *f)
{
    return f->rdi > 0x7FFFFFFF ? ERROR_INVALID : identity_set_group((uint32_t)f->rdi);
}

static int64_t sys_getgroups(struct interrupt_frame *f)
{
    const struct identity *i = identity_current();
    if (f->rsi < (uint64_t)i->group_count)
        return ERROR_INVALID;
    int error = user_write(f->rdi, i->groups, (uint64_t)i->group_count * 4);
    return error ? error : i->group_count;
}

static int64_t sys_setgroups(struct interrupt_frame *f)
{
    uint32_t groups[MAX_GROUPS];
    if (f->rsi > MAX_GROUPS)
        return ERROR_INVALID;
    int error = user_read(groups, f->rdi, f->rsi * 4);
    return error ? error : identity_set_groups(groups, (int)f->rsi);
}

static int64_t sys_umask(struct interrupt_frame *f)
{
    uint32_t old = identity_current()->umask;
    identity_current()->umask = f->rdi & 0777;
    return old;
}

static int64_t sys_power(struct interrupt_frame *f)
{
    if (identity_current()->uid)
        return ERROR_NOT_PERMITTED;
    return f->rdi == POWER_OFF ? power_off() : f->rdi == POWER_REBOOT ? power_reboot()
         : ERROR_INVALID;
}

static int64_t sys_setgroup(struct interrupt_frame *f)
{
    return process_set_group((int)f->rdi, (int)f->rsi);
}

static int64_t sys_getgroup(struct interrupt_frame *f)
{
    return process_get_group((int)f->rdi);
}

static int64_t sys_foreground(struct interrupt_frame *f)
{
    return process_set_foreground((int)f->rdi);
}

static int64_t sys_read_key(struct interrupt_frame *f)
{
    if (f->rdi == READ_KEY_CTRL_C)
        return process_in_foreground() && keyboard_take_ctrl_c();
    if (f->rdi != READ_KEY_WAIT || f->rsi > 1000000000)
        return ERROR_INVALID;
    int64_t key;
    do {
        int error = process_wait_foreground();
        if (error)
            return error;
        if (process_was_resumed())      // l'écran n'est plus comme il l'a laissé
            return KEY_RESUMED;
        key = keyboard_read((uint32_t)f->rsi);
    } while (key == KEYBOARD_NOT_OURS);
    return key;
}

static int64_t sys_console_size(struct interrupt_frame *f)
{
    uint32_t columns, rows, scale, cell_width, cell_height;
    if (!file_is_console(files(), (int)f->rdi) || f->rsi > CONSOLE_SIZE_CELL)
        return ERROR_INVALID;
    console_size(&columns, &rows, &scale);
    console_cell_size(&cell_width, &cell_height);
    if (f->rsi == CONSOLE_SIZE_CELL)
        return cell_width ? (int64_t)(cell_width | cell_height << 16) : ERROR_NO_DEVICE;
    return columns ? columns | rows << 16 : 80 | 25 << 16;      // pas d'écran
}

// Les pixels viennent du programme : on en prend une copie, que la console garde
// La partie de SYS_WIFI réservée à root : s'associer, échanger les clés
static int64_t sys_wifi_root(struct interrupt_frame *f)
{
    int action = (int)f->rdi, error;
    switch (action) {
    case WIFI_CONNECT: {
        struct wifi_connect request;
        error = user_read(&request, f->rdx, sizeof(request));
        return error ? error : wifi_call(action, 0, &request);
    }
    case WIFI_SET_KEYS: {
        struct wifi_keys keys;
        error = user_read(&keys, f->rdx, sizeof(keys));
        int64_t result = error ? error : wifi_call(action, 0, &keys);
        memset(&keys, 0, sizeof(keys));     // ne pas laisser de clés sur la pile
        return result;
    }
    case WIFI_TEST_KEYS: {
        struct wifi_keys keys;
        int64_t result = wifi_call(action, 0, &keys);
        return result ? result : user_write(f->rdx, &keys, sizeof(keys));
    }
    case WIFI_RECEIVE: case WIFI_SEND: case WIFI_TEST_GIVE: case WIFI_TEST_TAKE: {
        // Un message de clé, dans un sens ou dans l'autre
        int sending = action == WIFI_SEND || action == WIFI_TEST_GIVE;
        if (sending && (!f->rsi || f->rsi > WIFI_KEY_MESSAGE_MAX))
            return ERROR_MESSAGE_TOO_BIG;
        uint8_t *message = kmalloc(WIFI_KEY_MESSAGE_MAX);
        if (!message)
            return ERROR_NO_MEMORY;
        int64_t result = sending ? user_read(message, f->rdx, f->rsi) : 0;
        if (!result)
            result = wifi_call(action, f->rsi, message);
        if (!sending && result > 0 && (error = user_write(f->rdx, message, (uint64_t)result)))
            result = error;
        kfree(message);
        return result;
    }
    }
    return wifi_call(action, 0, 0);     // WIFI_DISCONNECT, ou une action inconnue
}

// La carte Wi-Fi : la voir, chercher les réseaux, lire la liste
static int64_t sys_wifi(struct interrupt_frame *f)
{
    if (f->rdi == WIFI_GET) {
        struct wifi_info info;
        int64_t result = wifi_call(WIFI_GET, 0, &info);
        int error = result == 1 ? user_write(f->rdx, &info, sizeof(info)) : 0;
        return error ? error : result;
    }
    if (f->rdi >= WIFI_CONNECT) {
        // Changer de réseau concerne toute la machine : root seulement
        if (identity_current()->uid)
            return ERROR_NOT_PERMITTED;
        return sys_wifi_root(f);
    }
    if (f->rdi != WIFI_NETWORKS)
        return wifi_call((int)f->rdi, 0, 0);
    uint64_t max = f->rsi < WIFI_NETWORKS_MAX ? f->rsi : WIFI_NETWORKS_MAX;
    if (!max)
        return 0;
    struct wifi_network *list = kmalloc(max * sizeof(*list));  // trop gros pour la pile
    if (!list)
        return ERROR_NO_MEMORY;
    int64_t count = wifi_call(WIFI_NETWORKS, max, list);
    if (count > 0) {
        int error = user_write(f->rdx, list, (uint64_t)count * sizeof(*list));
        if (error)
            count = error;
    }
    kfree(list);
    return count;
}

static int64_t sys_console_image(struct interrupt_frame *f)
{
    uint32_t columns, rows, scale, cell_width, cell_height;
    if (!file_is_console(files(), (int)f->rdi))
        return ERROR_NOT_CONSOLE;
    console_size(&columns, &rows, &scale);
    console_cell_size(&cell_width, &cell_height);
    // Pas plus grande que l'écran : la mémoire demandée ici est donc bornée, elle aussi
    uint64_t width = f->rdx, height = f->r10;
    if (!width || !height || width > columns * cell_width || height > rows * cell_height)
        return ERROR_INVALID;
    uint32_t *pixels = kmalloc(width * height * 4);
    if (!pixels)
        return ERROR_NO_MEMORY;
    int error = user_read(pixels, f->rsi, width * height * 4);
    if (!error)
        error = kprint_image(console_current(), pixels, (uint32_t)width, (uint32_t)height);
    if (error)
        kfree(pixels);
    return error;
}

// Une capture d'écran. La console la dessine dans la mémoire du noyau, verrou fermé,
// puis on la copie chez le programme : sa mémoire à lui peut manquer en cours de route,
// ce qu'il ne faut pas découvrir avec un verrou en main.
static int64_t sys_console_capture(struct interrupt_frame *f)
{
    uint32_t width, height;
    if (f->rdi > CONSOLE_COUNT)
        return ERROR_INVALID;
    int mine = console_current(), console = f->rdi ? (int)f->rdi - 1 : mine;
    if (console != mine && identity_current()->uid)     // l'écran de quelqu'un d'autre
        return ERROR_NOT_PERMITTED;
    console_screen_size(&width, &height);
    if (!width || !height)
        return ERROR_NO_DEVICE;
    uint64_t size = (uint64_t)width * height * 4;
    if (f->rdx) {
        if (f->rdx < size)
            return ERROR_INVALID;
        uint32_t *pixels = kmalloc(size);
        if (!pixels)
            return ERROR_NO_MEMORY;
        int error = kprint_capture(console, pixels);
        if (!error)
            error = user_write(f->rsi, pixels, size);
        kfree(pixels);
        if (error)
            return error;
    }
    return (int64_t)(width | (uint64_t)height << 16);
}

static int64_t sys_console(struct interrupt_frame *f)
{
    if (f->rsi && identity_current()->uid)      // prendre la place d'un autre, son écran...
        return ERROR_NOT_PERMITTED;
    if (f->rdi == CONSOLE_HANG_UP)
        return identity_current()->uid ? ERROR_NOT_PERMITTED : process_hang_up();
    if (f->rdi == CONSOLE_USE && f->rsi <= CONSOLE_COUNT)
        return process_use_console((int)f->rsi);
    if (f->rdi != CONSOLE_SHOW || f->rsi < 1 || f->rsi > CONSOLE_COUNT)
        return ERROR_INVALID;
    kprint_show_console((int)f->rsi - 1);
    return 0;
}

static int64_t sys_kernel(struct interrupt_frame *f)
{
    char line[256];
    int64_t length = user_read_text(line, f->rdi, sizeof(line));
    if (length < 0)
        return length;
    return prompt_run(line) ? 0 : ERROR_NOT_FOUND;
}

// ── Le réseau ──
// Le nœud d'une socket ouverte, à rendre avec node_put
static int socket_of(int fd, struct node **n)
{
    int flags, error = file_node(files(), fd, n, &flags);
    if (!error && (*n)->type != NODE_SOCKET) {
        node_put(*n);
        error = ERROR_NOT_SOCKET;
    }
    return error;
}

// L'adresse que donne le programme, de la taille de struct socket_address
static int read_address(uint64_t address, uint64_t length, struct socket_address *a)
{
    if (length < sizeof(*a))
        return ERROR_INVALID;
    return user_read(a, address, sizeof(*a));
}

// Rend une adresse au programme : `address` peut être 0, et `length` (un int chez
// lui) dit combien de place il a ; il reçoit la taille vraie
static int write_address(uint64_t address, uint64_t length, const struct socket_address *a)
{
    int room;
    if (!address)
        return 0;
    int error = user_read(&room, length, sizeof(room));
    if (error)
        return error;
    if (room < 0)
        return ERROR_INVALID;
    error = user_write(address, a, (uint64_t)room < sizeof(*a) ? (uint64_t)room : sizeof(*a));
    room = sizeof(*a);
    return error ? error : user_write(length, &room, sizeof(room));
}

static int64_t sys_socket(struct interrupt_frame *f)
{
    return socket_open(files(), (int)f->rdi, (int)f->rsi, (int)f->rdx);
}

// bind et connect se ressemblent
static int64_t with_address(struct interrupt_frame *f, int connect)
{
    struct socket_address a;
    struct node *n;
    int error = read_address(f->rsi, f->rdx, &a);
    if (!error)
        error = socket_of((int)f->rdi, &n);
    if (error)
        return error;
    error = connect ? socket_connect(n, &a) : socket_bind(n, &a);
    node_put(n);
    return error;
}

static int64_t sys_bind(struct interrupt_frame *f) { return with_address(f, 0); }
static int64_t sys_connect(struct interrupt_frame *f) { return with_address(f, 1); }

static int64_t sys_listen(struct interrupt_frame *f)
{
    struct node *n;
    int error = socket_of((int)f->rdi, &n);
    if (error)
        return error;
    error = socket_listen(n, (int)f->rsi);
    node_put(n);
    return error;
}

static int64_t sys_accept(struct interrupt_frame *f)
{
    struct socket_address a;
    struct node *n;
    int error = f->rsi ? user_check(f->rdx, sizeof(int), 1) : 0;
    if (!error)
        error = socket_of((int)f->rdi, &n);
    if (error)
        return error;
    int fd = socket_accept(files(), n, &a);
    node_put(n);
    if (fd >= 0 && (error = write_address(f->rsi, f->rdx, &a))) {
        file_close(files(), fd);
        return error;
    }
    return fd;
}

#define MESSAGE_SIZE 65536ull       // copié à la fois

static int64_t sys_send_to(struct interrupt_frame *f)
{
    struct socket_address a;
    struct node *n;
    uint64_t length = f->rdx < MESSAGE_SIZE ? f->rdx : MESSAGE_SIZE;
    int error = f->r8 ? read_address(f->r8, f->r9, &a) : 0;
    if (error || (error = socket_of((int)f->rdi, &n)))
        return error;
    uint8_t *buffer = kmalloc(length ? length : 1);
    int64_t result = buffer ? user_read(buffer, f->rsi, length) : ERROR_NO_MEMORY;
    if (!result)
        result = socket_send_to(n, buffer, length, f->r8 ? &a : 0);
    kfree(buffer);
    node_put(n);
    if (result == ERROR_BROKEN_PIPE)
        process_kill((int)process_current()->pid, SIGNAL_PIPE);
    return result;
}

static int64_t sys_receive_from(struct interrupt_frame *f)
{
    struct socket_address a;
    struct node *n;
    uint64_t length = f->rdx < MESSAGE_SIZE ? f->rdx : MESSAGE_SIZE;
    int error = user_check(f->rsi, length, 1);
    if (!error && f->r8)
        error = user_check(f->r9, sizeof(int), 1);
    if (error || (error = socket_of((int)f->rdi, &n)))
        return error;
    uint8_t *buffer = kmalloc(length ? length : 1);
    int64_t result = buffer ? socket_receive_from(n, buffer, length, &a) : ERROR_NO_MEMORY;
    if (result > 0 && (error = user_write(f->rsi, buffer, (uint64_t)result)))
        result = error;
    if (result >= 0 && (error = write_address(f->r8, f->r9, &a)))
        result = error;
    kfree(buffer);
    node_put(n);
    return result;
}

static int64_t sys_shutdown(struct interrupt_frame *f)
{
    struct node *n;
    int error = socket_of((int)f->rdi, &n);
    if (error)
        return error;
    error = socket_shutdown(n, (int)f->rsi);
    node_put(n);
    return error;
}

static int64_t names(struct interrupt_frame *f, int peer)
{
    struct socket_address a;
    struct node *n;
    int error = user_check(f->rdx, sizeof(int), 1);
    if (error || (error = socket_of((int)f->rdi, &n)))
        return error;
    error = socket_name(n, &a, peer);
    node_put(n);
    return error ? error : write_address(f->rsi, f->rdx, &a);
}

static int64_t sys_socket_name(struct interrupt_frame *f) { return names(f, 0); }
static int64_t sys_peer_name(struct interrupt_frame *f) { return names(f, 1); }

static int64_t sys_set_option(struct interrupt_frame *f)
{
    uint8_t value[16];
    struct node *n;
    if (f->r8 > sizeof(value))
        return ERROR_INVALID;
    int error = user_read(value, f->r10, f->r8);
    if (error || (error = socket_of((int)f->rdi, &n)))
        return error;
    error = socket_set_option(n, (int)f->rsi, (int)f->rdx, value, (int)f->r8);
    node_put(n);
    return error;
}

static int64_t sys_clock(struct interrupt_frame *f)
{
    (void)f;
    return (int64_t)clock_us();
}

static int64_t sys_network(struct interrupt_frame *f)
{
    struct interface_info info;
    int error = 0;
    if (f->rdi == NETWORK_GET)
        error = user_check(f->rdx, sizeof(info), 1);
    else
        error = user_read(&info, f->rdx, sizeof(info));
    if (error)
        return error;
    int result = network_call((int)f->rdi, f->rsi, &info);
    if (result == 1 && f->rdi == NETWORK_GET && (error = user_write(f->rdx, &info, sizeof(info))))
        return error;
    return result;
}

static const handler handlers[] = {
    [SYS_READ] = sys_read, [SYS_WRITE] = sys_write, [SYS_OPEN] = sys_open,
    [SYS_MMAP] = sys_mmap, [SYS_MUNMAP] = sys_munmap, [SYS_MPROTECT] = sys_mprotect,
    [SYS_MSYNC] = sys_msync, [SYS_CLOSE] = sys_close, [SYS_SEEK] = sys_seek, [SYS_BRK] = sys_brk,
    [SYS_PIPE] = sys_pipe, [SYS_DUP2] = sys_dup2, [SYS_GETPID] = sys_getpid,
    [SYS_FORK] = sys_fork, [SYS_EXEC] = sys_exec, [SYS_EXIT] = sys_exit,
    [SYS_WAIT] = sys_wait, [SYS_KILL] = sys_kill, [SYS_GETCWD] = sys_getcwd,
    [SYS_CHDIR] = sys_chdir, [SYS_MKDIR] = sys_mkdir, [SYS_RMDIR] = sys_rmdir,
    [SYS_UNLINK] = sys_unlink, [SYS_GETPPID] = sys_getppid, [SYS_SYNC] = sys_sync,
    [SYS_TIME] = sys_time, [SYS_SIGNAL] = sys_signal, [SYS_LIST] = sys_list,
    [SYS_INFO] = sys_info, [SYS_FILE_INFO] = sys_file_info, [SYS_SLEEP] = sys_sleep, [SYS_KERNEL] = sys_kernel,
    [SYS_TYPE] = sys_type, [SYS_SETGROUP] = sys_setgroup,
    [SYS_GETGROUP] = sys_getgroup, [SYS_FOREGROUND] = sys_foreground,
    [SYS_READ_KEY] = sys_read_key, [SYS_CONSOLE_SIZE] = sys_console_size,
    [SYS_SAME] = sys_same, [SYS_RENAME] = sys_rename, [SYS_SET_TIME] = sys_set_time,
    [SYS_LINK] = sys_link, [SYS_CHMOD] = sys_chmod, [SYS_CHOWN] = sys_chown,
    [SYS_ACCESS] = sys_access, [SYS_UMASK] = sys_umask, [SYS_GETUID] = sys_getuid,
    [SYS_GETGID] = sys_getgid, [SYS_GETEUID] = sys_geteuid, [SYS_GETEGID] = sys_getegid,
    [SYS_SETUID] = sys_setuid, [SYS_SETGID] = sys_setgid,
    [SYS_GETGROUPS] = sys_getgroups, [SYS_SETGROUPS] = sys_setgroups,
    [SYS_SIGNAL_RETURN] = sys_signal_return, [SYS_SIGNAL_BLOCK] = sys_signal_block,
    [SYS_SIGNAL_WAIT] = sys_signal_wait, [SYS_ALARM] = sys_alarm,
    [SYS_DISK_INFO] = sys_disk_info, [SYS_POWER] = sys_power, [SYS_CONSOLE] = sys_console,
    [SYS_SOCKET] = sys_socket, [SYS_CONNECT] = sys_connect, [SYS_ACCEPT] = sys_accept,
    [SYS_SEND_TO] = sys_send_to, [SYS_RECEIVE_FROM] = sys_receive_from,
    [SYS_SHUTDOWN] = sys_shutdown, [SYS_BIND] = sys_bind, [SYS_LISTEN] = sys_listen,
    [SYS_SOCKET_NAME] = sys_socket_name, [SYS_PEER_NAME] = sys_peer_name,
    [SYS_SET_OPTION] = sys_set_option, [SYS_NETWORK] = sys_network, [SYS_CLOCK] = sys_clock,
    [SYS_CONSOLE_IMAGE] = sys_console_image, [SYS_WIFI] = sys_wifi,
    [SYS_CONSOLE_CAPTURE] = sys_console_capture, [SYS_POLL] = sys_poll,
};
#define HANDLER_COUNT (sizeof(handlers) / sizeof(handlers[0]))

// Appelée par entry.asm, interruptions coupées. `f` est l'état du programme : RAX
// y reçoit le résultat, qu'il retrouvera en revenant.
void syscall_dispatch(struct interrupt_frame *f)
{
    interrupts_enable();
    uint64_t number = f->rax;
    f->rax = number < HANDLER_COUNT && handlers[number] ? (uint64_t)handlers[number](f)
                                                        : (uint64_t)ERROR_NO_CALL;
    process_before_user(f);
}
