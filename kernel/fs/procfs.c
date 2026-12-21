// kernel/fs/procfs.c : l'état du noyau, lisible comme des fichiers
//
// Ces fichiers n'existent nulle part : leur texte est fabriqué à chaque lecture.
// Les noms sont ceux de Linux, avec des textes plus courts.
//
// Chaque processus a aussi un dossier à son numéro, et /proc/self est celui du programme
// qui le demande. On ne retient que le numéro : si le processus se termine entre-temps,
// ses fichiers sont simplement vides.
//
// Un nœud est créé à chaque ouverture. Il garde le texte de sa première lecture, car un
// programme le lit souvent en plusieurs fois : s'il changeait au milieu, des lignes
// manqueraient ou reviendraient deux fois. Relire au début donne un texte neuf.
#include "fs/procfs.h"
#include "arch/x86_64/smp.h"
#include "arch/x86_64/timer.h"
#include "drivers/fw_cfg.h"
#include "drivers/pci.h"
#include "drivers/usb/usb.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "mm/pmm.h"
#include "net/socket.h"
#include "proc/describe.h"
#include "proc/process.h"
#include "sched/scheduler.h"
#include "sync/mutex.h"
#include "version.h"

#define TEXT_SIZE 16384

// Le nom du processeur, tel que le fabricant l'a gravé : CPUID 0x80000002 à 0x80000004
// donnent chacun 16 caractères (« Intel(R) Core(TM) i9-14900K »). Vide s'il n'y en a pas.
static void cpu_name(char name[49])
{
    uint32_t r[12], highest;
    __asm__ volatile ("cpuid" : "=a"(highest) : "a"(0x80000000u) : "ebx", "ecx", "edx");
    name[0] = 0;
    if (highest < 0x80000004u)
        return;
    for (uint32_t i = 0; i < 3; i++)
        __asm__ volatile ("cpuid" : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]),
                          "=d"(r[i * 4 + 3]) : "a"(0x80000002u + i));
    memcpy(name, r, 48);
    name[48] = 0;
    size_t skip = 0;                    // certains commencent par des espaces
    while (name[skip] == ' ')
        skip++;
    for (size_t i = 0; skip && i + skip <= 48; i++)
        name[i] = name[i + skip];
}

static int cpuinfo(char *text, int size)
{
    char name[49];
    int n = 0;
    cpu_name(name);
    for (int i = 0; i < cpu_online_count && n < size; i++)
        n += format_text(text + n, size - n, "processor : %d\napicid    : %u\nmodel name: %s\n\n",
                         i, cpus[i]->apic_id, name);
    return n;
}

static int meminfo(char *text, int size)
{
    return format_text(text, size, "MemFree:  %8lu kB\nMemTotal: %8lu kB\n",
                       pmm_free_pages() * 4, pmm_total_pages() * 4);
}

static int mount_list(char *text, int size)
{
    const char *path, *name;
    int n = 0;
    for (int i = 0; n < size && vfs_mount_info(i, &path, &name); i++)
        n += format_text(text + n, size - n, "%s on %s\n", name, path);
    return n;
}

static int uptime(char *text, int size)
{
    uint64_t ticks = timer_ticks();
    return format_text(text, size, "%lu.%02lu\n", ticks / TIMER_HZ,
                       ticks % TIMER_HZ * 100 / TIMER_HZ);
}

// Le temps passé à travailler et à ne rien faire, en centièmes de seconde
static int stat(char *text, int size)
{
    int n = 0;
    for (int i = 0; i < cpu_online_count && n < size; i++) {
        uint64_t total = __atomic_load_n(&cpus[i]->ticks, __ATOMIC_RELAXED);
        uint64_t idle = __atomic_load_n(&cpus[i]->idle->ticks, __ATOMIC_RELAXED);
        idle = idle < total ? idle : total;
        n += format_text(text + n, size - n, "cpu%d busy %lu idle %lu\n", i,
                         (total - idle) * 100 / TIMER_HZ, idle * 100 / TIMER_HZ);
    }
    return n;
}

static int version(char *text, int size)
{
    return format_text(text, size, "denyx " DENYX_VERSION ", x86-64\n");
}

// Les périphériques PCI : adresse, fabricant:modèle, classe. La commande lspci met des noms.
static struct { char *text; int size, length; } pci_text;   // text_lock les protège

static void add_pci_device(const struct pci_device *d)
{
    if (pci_text.length < pci_text.size)
        pci_text.length += format_text(pci_text.text + pci_text.length,
                                       pci_text.size - pci_text.length,
                                       "%02x:%02x.%d %04x:%04x %06x\n", d->bus, d->slot,
                                       d->function, d->vendor, d->device, d->class);
}

static int pci(char *text, int size)
{
    pci_text.text = text;
    pci_text.size = size;
    pci_text.length = 0;
    pci_scan(add_pci_device);
    return pci_text.length;
}

// Ce que QEMU demande au démarrage (make run LOGIN=root). Sur un vrai PC : rien.
// Lu une seule fois : deux programmes ne peuvent pas interroger QEMU en même temps.
static char login[32];

static int options(char *text, int size)
{
    return format_text(text, size, login[0] ? "login=%s\n" : "%s\n", login);
}

static const struct {
    const char *name;
    int (*write_text)(char *text, int size);    // renvoie la longueur
} files[] = {
    { "cmdline", options }, { "cpuinfo", cpuinfo }, { "meminfo", meminfo }, { "mounts", mount_list },
    { "processes", process_list },
    { "pci", pci }, { "stat", stat }, { "uptime", uptime }, { "usb", usb_describe },
    { "version", version }, { "network", net_describe }, { "arp", arp_describe },
    { "sockets", socket_describe },
};
#define FILE_COUNT (sizeof(files) / sizeof(files[0]))

// ── Les fichiers des processus ──
static const struct {
    const char *name;
    uint32_t mode;                          // le détail ne regarde que son propriétaire
    int (*write_text)(uint32_t pid, char *text, int size);
} details[] = {
    { "cmdline", 0444, describe_command }, { "cwd", 0400, describe_directory },
    { "files", 0400, describe_files }, { "maps", 0400, describe_memory },
    { "status", 0444, describe_status },
};
#define DETAIL_COUNT (int)(sizeof(details) / sizeof(details[0]))
#define FOLDER       (-1)

struct proc_node {
    struct node node;                       // en premier : voir own()
    uint32_t pid;                           // 0 : un fichier de /proc lui-même
    int index;                              // dans details ou dans files, ou FOLDER
    char *text;
    uint64_t length;
};
static struct mutex text_lock;              // protège le texte de tous

static struct proc_node *own(struct node *n)
{
    return (struct proc_node *)n;
}

static void release(struct node *n)
{
    kfree(own(n)->text);
    kfree(n);
}

static int64_t read(struct node *node, void *buffer, uint64_t offset, uint64_t count)
{
    struct proc_node *n = own(node);
    mutex_lock(&text_lock);
    if (!n->text || offset == 0) {
        if (!n->text)
            n->text = kmalloc(TEXT_SIZE);
        if (!n->text) {
            mutex_unlock(&text_lock);
            return ERROR_NO_MEMORY;
        }
        n->length = (uint64_t)(n->pid ? details[n->index].write_text(n->pid, n->text, TEXT_SIZE)
                                      : files[n->index].write_text(n->text, TEXT_SIZE));
    }
    if (offset >= n->length)
        count = 0;
    else if (count > n->length - offset)
        count = n->length - offset;
    memcpy(buffer, n->text + offset, count);
    mutex_unlock(&text_lock);
    return (int64_t)count;
}

static void process_info(struct node *n, struct file_info *info)
{
    int i = own(n)->index;
    info->number = own(n)->pid;
    if (!own(n)->pid)
        return;
    process_owner(own(n)->pid, &info->uid, &info->gid);     // sinon root : il est fini
    info->mode = i == FOLDER ? 0555 : details[i].mode;
}

static int new_node(uint32_t pid, int index, struct node **found);

static int detail_find(struct node *directory, const char *name, struct node **found)
{
    for (int i = 0; i < DETAIL_COUNT; i++)
        if (string_equal(details[i].name, name))
            return new_node(own(directory)->pid, i, found);
    return ERROR_NOT_FOUND;
}

static int detail_list(struct node *directory, uint64_t position, struct directory_entry *e)
{
    (void)directory;
    if (position >= (uint64_t)DETAIL_COUNT)
        return 0;
    memcpy(e->name, details[position].name, string_length(details[position].name) + 1);
    e->type = NODE_FILE;
    e->size = 0;
    return 1;
}

static int new_node(uint32_t pid, int index, struct node **found)
{
    static const struct node_operations
        folder_operations = { .find = detail_find, .list = detail_list, .info = process_info,
                              .release = release },
        file_operations = { .read = read, .info = process_info, .release = release };
    struct proc_node *n = kmalloc(sizeof(*n));
    if (!n)
        return ERROR_NO_MEMORY;
    *n = (struct proc_node){ .pid = pid, .index = index, .node = {
        .operations = index == FOLDER ? &folder_operations : &file_operations,
        .type = index == FOLDER ? NODE_DIRECTORY : NODE_FILE, .references = 1 } };
    *found = &n->node;
    return 0;
}

static int find_process(const char *name, struct node **found)
{
    const struct process *me = process_current();
    uint32_t pid = 0, uid, gid;
    if (string_equal(name, "self"))
        pid = me ? me->pid : 0;
    else
        for (const char *c = name; *c; c++) {
            if (*c < '0' || *c > '9' || pid > 100000000 || (c > name && !pid))
                return ERROR_NOT_FOUND;
            pid = pid * 10 + (uint32_t)(*c - '0');
        }
    return pid && process_owner(pid, &uid, &gid) ? new_node(pid, FOLDER, found)
                                                 : ERROR_NOT_FOUND;
}

// ── Le dossier /proc ──
static int find(struct node *directory, const char *name, struct node **found)
{
    (void)directory;
    for (unsigned i = 0; i < FILE_COUNT; i++)
        if (string_equal(files[i].name, name))
            return new_node(0, (int)i, found);
    return find_process(name, found);
}

static int list(struct node *directory, uint64_t position, struct directory_entry *e)
{
    (void)directory;
    if (position >= FILE_COUNT) {           // « self » se trouve, mais n'est pas listé
        uint32_t pid = process_number(position - FILE_COUNT);
        format_text(e->name, sizeof(e->name), "%u", pid);
        e->type = NODE_DIRECTORY;
        e->size = 0;
        return pid != 0;
    }
    memcpy(e->name, files[position].name, string_length(files[position].name) + 1);
    e->type = NODE_FILE;
    e->size = 0;                            // inconnue avant de le fabriquer
    return 1;
}

struct node *procfs_init(void)
{
    static const struct node_operations root_operations = { .find = find, .list = list };
    static struct node root = { .operations = &root_operations, .type = NODE_DIRECTORY,
                                .references = 1 };
    if (!fw_cfg_read("opt/denyx/login", login, sizeof(login)))
        login[0] = 0;
    return &root;
}
