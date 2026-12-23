// kernel/init/file_test.c : les vérifications de make test-files et test-ext2
#include "init/file_test.h"
#include "drivers/fw_cfg.h"
#include "fs/ext2.h"
#include "fs/file.h"
#include "init/sched_test.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "lib/string.h"
#include "mm/pmm.h"

#define THREADS 8
#define ROUNDS  200
#define BIG     300000

#define expect(value, wanted) check(value, wanted, #value)

static void check(int64_t got, int64_t wanted, const char *what)
{
    if (got != wanted)
        panic("files: %s gave %ld instead of %ld", what, got, wanted);
}

static struct file_table *t = &kernel_files;
static char root[32];                   // le dossier où travailler

// Le chemin d'un fichier de ce dossier
#define IN_ROOT(name) ({ static char p_[64]; format_text(p_, sizeof(p_), "%s" name, root); p_; })

static int64_t create(const char *path, enum node_type type)
{
    struct node *n;
    int error = vfs_create(path, type, &n);
    if (!error)
        node_put(n);
    return error;
}

static int count_entries(const char *path)
{
    struct directory_entry e;
    int fd = file_open(t, path, OPEN_READ), n = 0;
    while (file_list(t, fd, &e) == 1)
        n++;
    expect(file_close(t, fd), 0);
    return n;
}

static void test_paths(void)
{
    static char long_name[300];
    expect(file_open(t, "/nothing", OPEN_READ), ERROR_NOT_FOUND);
    expect(file_open(t, "/etc/motd/x", OPEN_READ), ERROR_NOT_DIRECTORY);
    expect(file_open(t, "/etc/motd/..", OPEN_READ), ERROR_NOT_DIRECTORY);
    expect(file_open(t, "/etc", OPEN_WRITE), ERROR_IS_DIRECTORY);
    expect(file_open(t, "/proc/version", OPEN_WRITE), ERROR_READ_ONLY);
    expect(create("/etc", NODE_DIRECTORY), ERROR_EXISTS);
    expect(create("/proc/x", NODE_FILE), ERROR_READ_ONLY);
    expect(create("/", NODE_DIRECTORY), ERROR_INVALID);
    expect(vfs_remove("/etc"), ERROR_NOT_EMPTY);
    expect(vfs_remove("/dev"), ERROR_BUSY);
    memset(long_name, 'a', sizeof(long_name) - 1);
    expect(create(long_name, NODE_FILE), ERROR_NAME_TOO_LONG);
    // Le même fichier, par plusieurs chemins qui traversent /dev et /proc
    static const char *same[] = { "/etc/motd", "etc/motd", "//etc///motd", "/../etc/./motd",
                                  "/dev/../etc/motd", "/home/../proc/../etc/motd" };
    struct node *first = 0, *n;
    for (unsigned i = 0; i < sizeof(same) / sizeof(same[0]); i++) {
        expect(vfs_find(same[i], &n), 0);
        if (!first) {                       // gardé, pour qu'un autre fichier ne
            first = n;                      // prenne pas son adresse
            continue;
        }
        expect(n == first, 1);
        node_put(n);
    }
    node_put(first);
    kprintf("  paths and errors: ok\n");
}

static void test_content(void)
{
    static uint8_t buffer[1000];
    expect(create(IN_ROOT(""), NODE_DIRECTORY), 0);
    int fd = file_open(t, IN_ROOT("/big"), OPEN_READ_WRITE | OPEN_CREATE);
    for (int i = 0; i < BIG; i += 1000) {
        for (int n = 0; n < 1000; n++)
            buffer[n] = (uint8_t)((i + n) * 7 >> 3);
        expect(file_write(t, fd, buffer, 1000), 1000);
    }
    expect(file_seek(t, fd, 0, SEEK_FROM_START), 0);
    int64_t n, total = 0;
    while ((n = file_read(t, fd, buffer, 777)) > 0)
        for (int i = 0; i < n; i++, total++)
            expect(buffer[i], (uint8_t)(total * 7 >> 3));
    expect(total, BIG);
    // Écrire après la fin laisse un trou, rempli de zéros
    expect(file_seek(t, fd, 10, SEEK_FROM_END), BIG + 10);
    expect(file_write(t, fd, "x", 1), 1);
    expect(file_seek(t, fd, -2, SEEK_FROM_HERE), BIG + 9);
    expect(file_read(t, fd, buffer, 1000), 2);
    expect(buffer[0] == 0 && buffer[1] == 'x', 1);
    expect(file_seek(t, fd, -1, SEEK_FROM_START), ERROR_INVALID);

    // Effacé, il reste lisible tant qu'il est ouvert
    expect(vfs_remove(IN_ROOT("/big")), 0);
    expect(file_open(t, IN_ROOT("/big"), OPEN_READ), ERROR_NOT_FOUND);
    expect(file_seek(t, fd, 0, SEEK_FROM_END), BIG + 11);
    expect(file_close(t, fd), 0);
    expect(file_close(t, fd), ERROR_BAD_FD);

    // Écrire dans un fichier de l'archive le recopie : l'archive ne change pas
    fd = file_open(t, "/etc/init.conf", OPEN_READ_WRITE);
    int64_t size = file_seek(t, fd, 0, SEEK_FROM_END);
    // De la marge : ce fichier grossit avec chaque service ajouté (il a passé les
    // 1000 octets avec le Wi-Fi, et le test ne lisait que cela)
    static uint8_t original[8192], copy[8192];
    expect(size > 4 && size < (int64_t)sizeof(original), 1);
    file_seek(t, fd, 0, SEEK_FROM_START);
    expect(file_read(t, fd, original, sizeof(original)), size);
    file_seek(t, fd, 0, SEEK_FROM_START);
    expect(file_write(t, fd, "JUNK", 4), 4);
    file_seek(t, fd, 0, SEEK_FROM_START);
    expect(file_read(t, fd, copy, sizeof(copy)), size);
    expect(memory_equal(copy, "JUNK", 4) && memory_equal(copy + 4, original + 4,
                                                         (size_t)size - 4), 1);
    file_seek(t, fd, 0, SEEK_FROM_START);
    expect(file_write(t, fd, original, 4), 4);
    expect(file_close(t, fd), 0);
    kprintf("  contents: %d bytes written and read back\n", BIG);
}

static void test_descriptors(void)
{
    int fds[MAX_OPEN_FILES];
    for (int i = 0; i < MAX_OPEN_FILES; i++)
        expect(fds[i] = file_open(t, "/dev/null", OPEN_READ), i);
    expect(file_open(t, "/dev/null", OPEN_READ), ERROR_TOO_MANY_FILES);
    for (int i = 0; i < MAX_OPEN_FILES; i++)
        expect(file_close(t, fds[i]), 0);
    expect(file_read(t, 0, fds, 1), ERROR_BAD_FD);
    expect(file_read(t, -1, fds, 1), ERROR_BAD_FD);
    kprintf("  descriptors: %d opened and closed\n", MAX_OPEN_FILES);
}

// Plusieurs threads créent et effacent dans le même dossier, et ajoutent des
// lignes au même fichier
static void work(int number)
{
    char path[40], line[8];
    for (int i = 0; i < ROUNDS; i++) {
        format_text(path, sizeof(path), "%s/%d-%d", root, number, i);
        int fd = file_open(t, path, OPEN_READ_WRITE | OPEN_CREATE);
        expect(file_write(t, fd, path, sizeof(path)), sizeof(path));
        expect(file_close(t, fd), 0);
        if (i % 2)
            expect(vfs_remove(path), 0);
        format_text(line, sizeof(line), "%d......", number);
        fd = file_open(t, IN_ROOT("/log"), OPEN_WRITE | OPEN_CREATE | OPEN_APPEND);
        expect(file_write(t, fd, line, 7), 7);
        expect(file_close(t, fd), 0);
    }
}

static void test_threads(void)
{
    run_threads(THREADS, work);
    expect(count_entries(IN_ROOT("")), THREADS * ROUNDS / 2 + 1);
    int fd = file_open(t, IN_ROOT("/log"), OPEN_READ);      // aucune ligne perdue
    expect(file_seek(t, fd, 0, SEEK_FROM_END), THREADS * ROUNDS * 7);
    expect(file_close(t, fd), 0);
    char path[40];
    for (int n = 0; n < THREADS; n++)
        for (int i = 0; i < ROUNDS; i += 2) {
            format_text(path, sizeof(path), "%s/%d-%d", root, n, i);
            expect(vfs_remove(path), 0);
        }
    expect(vfs_remove(IN_ROOT("/log")), 0);
    expect(vfs_remove(IN_ROOT("")), 0);
    kprintf("  %d threads: %d files created and removed\n", THREADS, THREADS * ROUNDS);
}

void file_test(void)
{
    if (!fw_cfg_read("opt/denyx/filetest", root, sizeof(root)))
        return;
    kprintf("\nfile test in %s\n", root);
    uint64_t before = 0;
    for (int i = 0; i < 3; i++) {           // le 1er tour remplit le tas
        test_paths();
        test_content();
        test_descriptors();
        test_threads();
        thread_sleep_ms(200);               // laisser effacer les threads
        if (i == 0)
            before = pmm_free_pages();
    }
    if (pmm_free_pages() + 8 < before)
        panic("files: %lu free pages instead of %lu", pmm_free_pages(), before);
    // Linux doit pouvoir relire celui-ci, quand le dossier est sur un disque
    static const char text[] = "written by denyx\n";
    int fd = file_open(t, IN_ROOT(".txt"), OPEN_WRITE | OPEN_CREATE);
    expect(file_write(t, fd, text, sizeof(text) - 1), sizeof(text) - 1);
    expect(file_close(t, fd), 0);
    expect(ext2_sync_all(), 0);
    kprintf("file test passed\n");
}
