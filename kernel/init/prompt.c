// kernel/init/prompt.c : la console du noyau, pour dépanner
//
// Le vrai shell est un programme, /bin/sh, lancé par /bin/init. Cette console-ci fait partie du noyau :
// elle marche même quand aucun programme ne démarre, et montre le matériel. Depuis
// le shell, « kernel usb » exécute la commande usb d'ici.
#include "init/prompt.h"
#include "acpi/power.h"
#include "arch/x86_64/timer.h"
#include "block/block.h"
#include "console/console.h"
#include "console/line.h"
#include "drivers/usb/usb.h"
#include "fs/ext2.h"
#include "fs/file.h"
#include "lib/crc32.h"
#include "lib/kprintf.h"
#include "lib/string.h"
#include "lib/units.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "proc/process.h"

static void help(const char *text);

static void echo(const char *text)
{
    kprintf("%s\n", text);
}

static void memory(const char *text)
{
    (void)text;
    print_size(pmm_free_pages() * PAGE_SIZE);
    kprintf(" available\n");
}

static void uptime(const char *text)
{
    (void)text;
    kprintf("%lu s\n", timer_ticks() / TIMER_HZ);
}

static void usb(const char *text)
{
    (void)text;
    usb_print();
}

// ── Les fichiers ──
static void print_error(const char *what, int64_t error)
{
    kprintf("%s: %s\n", what, error_text((int)error));
}

static void ls(const char *path)
{
    struct directory_entry e;
    if (!*path)
        path = "/";
    int fd = file_open(&kernel_files, path, OPEN_READ), n;
    if (fd < 0) {
        print_error(path, fd);
        return;
    }
    while ((n = file_list(&kernel_files, fd, &e)) > 0) {
        if (e.type == NODE_FILE)
            kprintf("  %-28s %10lu\n", e.name, e.size);
        else if (e.type == NODE_DEVICE)
            kprintf("  %-28s %10s\n", e.name, "device");
        else
            kprintf("  %s/\n", e.name);
    }
    if (n < 0)
        print_error(path, n);
    file_close(&kernel_files, fd);
}

static void cat(const char *path)
{
    static char buffer[4096];
    char last = '\n';
    int64_t n = 0;
    int fd = file_open(&kernel_files, path, OPEN_READ);
    if (fd < 0) {
        print_error(path, fd);
        return;
    }
    while (!ctrl_c_pressed() && (n = file_read(&kernel_files, fd, buffer, sizeof(buffer))) > 0) {
        kprint_bytes(console_current(), buffer, (size_t)n, 1);
        last = buffer[n - 1];
    }
    if (last != '\n')                   // l'invite commence toujours une ligne
        kprintf("\n");
    if (n < 0)
        print_error(path, n);
    file_close(&kernel_files, fd);
}

// « write fichier texte » : ajoute une ligne à la fin du fichier
static void write(const char *text)
{
    char path[256];
    size_t n = 0;
    while (*text && *text != ' ' && n < sizeof(path) - 1)
        path[n++] = *text++;
    path[n] = 0;
    if (*text == ' ')
        text++;
    int fd = file_open(&kernel_files, path, OPEN_WRITE | OPEN_CREATE | OPEN_APPEND);
    int64_t error = fd;
    if (fd >= 0) {
        error = file_write(&kernel_files, fd, text, string_length(text));
        if (error >= 0)
            error = file_write(&kernel_files, fd, "\n", 1);
        file_close(&kernel_files, fd);
    }
    if (error < 0)
        print_error(path, error);
}

static void mkdir(const char *path)
{
    struct node *created;
    int error = vfs_create(path, NODE_DIRECTORY, &created);
    if (error)
        print_error(path, error);
    else
        node_put(created);
}

static void rm(const char *path)
{
    int error = vfs_remove(path);
    if (error)
        print_error(path, error);
}

static void copy(const char *text)
{
    static uint8_t buffer[32768];
    char from[256];
    size_t length = 0;
    while (*text && *text != ' ' && length < sizeof(from) - 1)
        from[length++] = *text++;
    from[length] = 0;
    while (*text == ' ')
        text++;
    int in = file_open(&kernel_files, from, OPEN_READ);
    if (in < 0) {
        print_error(from, in);
        return;
    }
    int out = file_open(&kernel_files, text, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    int64_t n = out, written;
    while (out >= 0 && !ctrl_c_pressed()
           && (n = file_read(&kernel_files, in, buffer, sizeof(buffer))) > 0) {
        written = file_write(&kernel_files, out, buffer, (uint64_t)n);
        if (written != n) {
            n = written < 0 ? written : ERROR_NO_SPACE;
            break;
        }
    }
    if (n < 0)
        print_error(text, n);
    if (out >= 0)
        file_close(&kernel_files, out);
    file_close(&kernel_files, in);
}

// « mount /dev/usb1p1 /mnt » : en lecture seule, sauf pour une partition DENYX-ROOT
static void mount(const char *text)
{
    char device[64];
    size_t length = 0;
    while (*text && *text != ' ' && length < sizeof(device) - 1)
        device[length++] = *text++;
    device[length] = 0;
    while (*text == ' ')
        text++;
    struct node *n, *root;
    // Vérifier le dossier d'abord : un ext2 ouvert ne se referme pas
    int error = vfs_find(text, &n);
    if (error == ERROR_NOT_FOUND)
        error = vfs_create(text, NODE_DIRECTORY, &n);
    if (!error) {
        error = n->type == NODE_DIRECTORY ? 0 : ERROR_NOT_DIRECTORY;
        node_put(n);
    }
    if (error) {
        print_error(text, error);
        return;
    }
    error = vfs_find(device, &n);
    if (error) {
        print_error(device, error);
        return;
    }
    struct block_device *b = block_from_node(n);
    error = b ? ext2_open(b, &root) : ERROR_INVALID;
    if (!error)
        error = vfs_mount(text, root, "ext2");
    node_put(n);
    if (error)
        print_error(device, error);
}

static void sync(const char *text)
{
    (void)text;
    int error = ext2_sync_all();
    if (error)
        print_error("sync", error);
}

// L'empreinte de tout un fichier ou de tout un disque, et la vitesse de lecture
#define SUM_BUFFER (256 * 1024)
static void sum(const char *path)
{
    uint8_t *buffer = kmalloc(SUM_BUFFER);
    int fd = buffer ? file_open(&kernel_files, path, OPEN_READ) : ERROR_NO_MEMORY;
    if (fd < 0) {
        print_error(path, fd);
        kfree(buffer);
        return;
    }
    uint64_t total = 0, start = timer_ticks();
    uint32_t value = 0;
    int64_t n = 0;
    int stopped = 0;
    while (!(stopped = ctrl_c_pressed())
           && (n = file_read(&kernel_files, fd, buffer, SUM_BUFFER)) > 0) {
        value = crc32(value, buffer, (size_t)n);
        total += (uint64_t)n;
    }
    uint64_t ticks = timer_ticks() - start;
    if (n < 0)
        print_error(path, n);
    else if (!stopped) {
        kprintf("%08x, %lu bytes", value, total);
        if (ticks > TIMER_HZ / 10) {
            kprintf(", ");
            print_size(total * TIMER_HZ / ticks);
            kprintf(" per second");
        }
        kprintf("\n");
    }
    file_close(&kernel_files, fd);
    kfree(buffer);
}

// « dump fichier position » : 256 octets, en hexadécimal et en texte
static void dump(const char *text)
{
    char path[256];
    uint8_t bytes[256];
    size_t length = 0;
    while (*text && *text != ' ' && length < sizeof(path) - 1)
        path[length++] = *text++;
    path[length] = 0;
    int64_t at = 0;
    while (*text == ' ')
        text++;
    while (*text >= '0' && *text <= '9' && at < 1ll << 58)
        at = at * 10 + *text++ - '0';
    int fd = file_open(&kernel_files, path, OPEN_READ);
    int64_t n = fd;
    if (fd >= 0) {
        file_seek(&kernel_files, fd, at, SEEK_FROM_START);
        n = file_read(&kernel_files, fd, bytes, sizeof(bytes));
        file_close(&kernel_files, fd);
    }
    if (n < 0)
        print_error(path, n);
    for (int64_t i = 0; i < n; i += 16) {
        kprintf("  %08lx ", (uint64_t)(at + i));
        for (int64_t k = i; k < i + 16; k++)
            if (k < n)
                kprintf(" %02x", bytes[k]);
            else
                kprintf("   ");
        kprintf("  ");
        for (int64_t k = i; k < i + 16 && k < n; k++)
            kprintf("%c", bytes[k] >= ' ' && bytes[k] < 127 ? bytes[k] : '.');
        kprintf("\n");
    }
}

static void reboot(const char *text)
{
    (void)text;
    power_reboot();
}

static void turn_off(const char *text)
{
    (void)text;
    int error = power_off();
    kprintf("poweroff: %s\n", error_text(error));
}

static void disks(const char *text)
{
    (void)text;
    block_print();
}

// « run /bin/ls /etc » : les mots sont séparés par une espace
static void run_program(const char *text)
{
    char words[256];
    const char *list[16];
    int count = 0;
    format_text(words, sizeof(words), "%s", text);
    for (char *c = words; *c && count < 15;) {
        while (*c == ' ')
            *c++ = 0;
        if (*c)
            list[count++] = c;
        while (*c && *c != ' ')
            c++;
    }
    list[count] = 0;
    int status = count ? process_run(list[0], list) : ERROR_NOT_FOUND;
    if (status < 0)
        print_error(count ? list[0] : "run", status);
}

static void start_init(const char *text)
{
    (void)text;
    run_program("/bin/init");
}

static void shell(const char *text)
{
    (void)text;
    run_program("/bin/sh");
}

// Pour ajouter une commande : écrire sa fonction et l'inscrire ici
static const struct {
    const char *name, *description;
    void (*run)(const char *text);      // reçoit ce qui suit le nom
    int root;                           // refusée aux autres utilisateurs
} commands[] = {
    { "help",   "shows this list",            help, 0 },
    { "echo",   "repeats the text after it",  echo, 0 },
    { "ls",     "lists a directory: ls /etc", ls, 0 },
    { "cat",    "shows a file: cat /etc/passwd", cat, 0 },
    { "write",  "adds a line to a file: write /tmp/note hello", write, 0 },
    { "cp",     "copies a file: cp /etc/motd /home/motd", copy, 0 },
    { "mkdir",  "creates a directory",        mkdir, 0 },
    { "rm",     "removes a file or an empty directory", rm, 0 },
    { "init",   "starts the services and the shell again", start_init, 0 },
    { "sh",     "starts only the shell",      shell, 0 },
    { "run",    "starts a program: run /bin/ls /etc", run_program, 0 },
    { "mount",  "shows a disk: mount /dev/usb1p1 /mnt", mount, 1 },
    { "sync",   "sends everything to the disks now", sync, 0 },
    { "disks",  "lists the disks and partitions", disks, 0 },
    { "dump",   "shows 256 bytes: dump /dev/usb0 512", dump, 0 },
    { "sum",    "reads a whole file or disk: sum /dev/usb0", sum, 0 },
    { "memory", "shows the available memory", memory, 0 },
    { "uptime", "time since the start",       uptime, 0 },
    { "usb",    "lists the USB devices",      usb, 0 },
    { "reboot", "restarts the PC",            reboot, 1 },
    { "poweroff", "turns the PC off",         turn_off, 1 },
};
#define COMMAND_COUNT (int)(sizeof(commands) / sizeof(commands[0]))

static void help(const char *text)
{
    (void)text;
    for (int i = 0; i < COMMAND_COUNT; i++)
        kprintf("  %-8s %s\n", commands[i].name, commands[i].description);
}

// Si la ligne commence par ce nom, renvoie ce qui le suit, sinon 0
static const char *match(const char *line, const char *name)
{
    while (*name)
        if (*line++ != *name++)
            return 0;
    if (*line == 0)
        return line;
    return *line == ' ' ? line + 1 : 0;
}

int prompt_run(const char *line)
{
    static struct mutex lock;           // ces commandes ne se partagent pas
    while (*line == ' ')
        line++;
    for (int i = 0; i < COMMAND_COUNT; i++) {
        const char *text = match(line, commands[i].name);
        if (!text)
            continue;
        // Celles-ci attendent un programme, qui peut lui-même nous appeler
        int alone = commands[i].run != run_program && commands[i].run != shell
                    && commands[i].run != start_init;
        if (!alone && process_current())
            return 0;
        if (commands[i].root && identity_current()->uid) {
            kprintf("%s: %s\n", commands[i].name, error_text(ERROR_NOT_PERMITTED));
            return 1;
        }
        if (alone)
            mutex_lock(&lock);
        commands[i].run(text);
        if (alone)
            mutex_unlock(&lock);
        return 1;
    }
    return 0;
}

void prompt(void)
{
    char line[256];
    kprint_show_console(0);
    console_set_color(WHITE);
    kprintf("This is the console of the kernel. Type help, or init for the shell.\n");
    for (;;) {
        kprintf("kernel> ");
        if (read_line(line, sizeof(line)) == LINE_READ && line[0] && !prompt_run(line))
            kprintf("unknown command: %s (try help)\n", line);
    }
}
