// libc/src/unistd.c : les appels système d'Unix
//
// La plupart ne font que mettre le bon numéro, puis ranger l'erreur dans errno.
#include "libc.h"
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <utime.h>

#define CALL(number, a, b, c) libc_result(syscall(number, (long)(a), (long)(b), (long)(c)))

// ── Les fichiers ──
int open(const char *path, int flags, ...)
{
    mode_t mode = 0666;
    if (flags & O_CREAT) {                  // le troisième argument n'existe qu'alors
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }
    return (int)CALL(SYS_OPEN, path, flags, mode);
}

int creat(const char *path, mode_t mode) { return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode); }
int close(int fd) { return (int)CALL(SYS_CLOSE, fd, 0, 0); }
ssize_t write(int fd, const void *b, size_t n) { return CALL(SYS_WRITE, fd, b, n); }
off_t lseek(int fd, off_t offset, int from) { return CALL(SYS_SEEK, fd, offset, from); }
int dup2(int from, int to) { return (int)CALL(SYS_DUP2, from, to, 0); }
int pipe(int fds[2]) { return (int)CALL(SYS_PIPE, fds, 0, 0); }
int access(const char *path, int rights) { return (int)CALL(SYS_ACCESS, path, rights, 0); }
int chdir(const char *path) { return (int)CALL(SYS_CHDIR, path, 0, 0); }
int rmdir(const char *path) { return (int)CALL(SYS_RMDIR, path, 0, 0); }
int unlink(const char *path) { return (int)CALL(SYS_UNLINK, path, 0, 0); }
int link(const char *path, const char *new_name) { return (int)CALL(SYS_LINK, path, new_name, 0); }
int rename(const char *from, const char *to) { return (int)CALL(SYS_RENAME, from, to, 0); }
int mkdir(const char *path, mode_t mode) { return (int)CALL(SYS_MKDIR, path, mode, 0); }
int chmod(const char *path, mode_t mode) { return (int)CALL(SYS_CHMOD, path, mode, 0); }
int chown(const char *path, uid_t uid, gid_t gid) { return (int)CALL(SYS_CHOWN, path, uid, gid); }
mode_t umask(mode_t mask) { return (mode_t)syscall(SYS_UMASK, mask, 0, 0); }
void sync(void) { syscall(SYS_SYNC, 0, 0, 0); }
int same_file(const char *a, const char *b) { return CALL(SYS_SAME, a, b, 0) == 1; }
int disk_info(const char *path, struct disk_info *i) { return (int)CALL(SYS_DISK_INFO, path, i, 0); }

ssize_t read(int fd, void *b, size_t n)
{
    libc_flush_before_waiting();
    return CALL(SYS_READ, fd, b, n);
}

// Le premier numéro libre : celui pour lequel fstat dit EBADF
int dup(int fd)
{
    struct stat s;
    if (fstat(fd, &s) < 0)
        return -1;
    for (int free = 0; free < 64; free++)
        if (fstat(free, &s) < 0 && errno == EBADF)
            return dup2(fd, free);
    return (int)libc_fail(EMFILE);
}

int isatty(int fd)
{
    int columns, rows;
    return console_size(fd, &columns, &rows) == 0;
}

char *getcwd(char *path, size_t size)
{
    return CALL(SYS_GETCWD, path, size, 0) < 0 ? 0 : path;
}

// denyx n'a pas de liens symboliques : il suffit de partir du dossier courant et de
// suivre le chemin mot par mot, « .. » retirant le dernier mot.
char *realpath(const char *path, char *resolved)
{
    char full[PATH_MAX];
    struct stat info;
    if (!path || !*path) {
        errno = path ? ENOENT : EINVAL;
        return 0;
    }
    if (stat(path, &info) < 0)
        return 0;
    size_t length = 0;
    if (path[0] != '/') {
        if (!getcwd(full, sizeof(full)))
            return 0;
        length = strlen(full);
        if (length == 1)                // « / » : chaque mot ajoutera sa propre barre
            length = 0;
    }
    while (*path) {
        size_t n = strcspn(path, "/");
        if (n == 2 && path[0] == '.' && path[1] == '.') {
            while (length && full[--length] != '/')
                ;
        } else if (n && !(n == 1 && path[0] == '.')) {
            if (length + 1 + n >= sizeof(full)) {
                errno = ENAMETOOLONG;
                return 0;
            }
            full[length++] = '/';
            memcpy(full + length, path, n);
            length += n;
        }
        path += n;
        while (*path == '/')
            path++;
    }
    if (!length)
        full[length++] = '/';
    full[length] = 0;
    if (!resolved && !(resolved = malloc(PATH_MAX)))
        return 0;
    return strcpy(resolved, full);
}

int truncate(const char *path, off_t length)
{
    if (length != 0)
        return (int)libc_fail(EINVAL);
    int fd = open(path, O_WRONLY | O_TRUNC);
    return fd < 0 ? -1 : close(fd);
}

int utime(const char *path, const struct utimbuf *times)
{
    return (int)CALL(SYS_SET_TIME, path, times ? times->modtime : 0, 0);
}

ssize_t write_all(int fd, const void *buffer, size_t count)
{
    const char *bytes = buffer;
    for (size_t done = 0; done < count;) {
        ssize_t n = write(fd, bytes + done, count - done);
        if (n <= 0)
            return n < 0 ? -1 : libc_fail(EIO);
        done += (size_t)n;
    }
    return (ssize_t)count;
}

// ── Ce qu'on sait d'un fichier ──
static void to_stat(const struct file_info *i, struct stat *s)
{
    static const mode_t types[] = {
        [NODE_FILE] = S_IFREG, [NODE_DIRECTORY] = S_IFDIR, [NODE_DEVICE] = S_IFCHR,
        [NODE_PIPE] = S_IFIFO, [NODE_SOCKET] = S_IFSOCK,
    };
    memset(s, 0, sizeof(*s));
    s->st_ino = i->number;
    s->st_mode = (i->type <= NODE_SOCKET ? types[i->type] : 0) | (i->mode & 07777);
    s->st_nlink = i->links;
    s->st_uid = i->uid;
    s->st_gid = i->gid;
    s->st_size = (off_t)i->size;
    s->st_blksize = 4096;
    s->st_blocks = (blkcnt_t)((i->used + 511) / 512);
    s->st_atime = s->st_mtime = i->modify_time;
    s->st_ctime = i->change_time;
}

int stat(const char *path, struct stat *s)
{
    struct file_info info;
    if (CALL(SYS_INFO, path, &info, 0) < 0)
        return -1;
    to_stat(&info, s);
    return 0;
}

int lstat(const char *path, struct stat *s) { return stat(path, s); }

int fstat(int fd, struct stat *s)
{
    struct file_info info;
    if (CALL(SYS_FILE_INFO, fd, &info, 0) < 0)
        return -1;
    to_stat(&info, s);
    return 0;
}

// ── Les processus ──
pid_t fork(void)
{
    libc_flush_all();                   // sinon l'enfant aurait une copie du tampon
    return (pid_t)CALL(SYS_FORK, 0, 0, 0);
}

int execve(const char *path, char *const argv[], char *const envp[])
{
    libc_flush_all();                   // sinon ce qui attend serait perdu
    return (int)CALL(SYS_EXEC, path, argv, envp);
}

int execv(const char *path, char *const argv[]) { return execve(path, argv, environ); }

pid_t waitpid(pid_t pid, int *status, int options)
{
    libc_flush_before_waiting();
    return (pid_t)CALL(SYS_WAIT, pid, status, options);
}

pid_t wait(int *status) { return waitpid(-1, status, 0); }

void _exit(int code)
{
    for (;;)
        syscall(SYS_EXIT, code, 0, 0);
}

pid_t getpid(void) { return (pid_t)syscall(SYS_GETPID, 0, 0, 0); }
pid_t getppid(void) { return (pid_t)syscall(SYS_GETPPID, 0, 0, 0); }
int setpgid(pid_t pid, pid_t group) { return (int)CALL(SYS_SETGROUP, pid, group, 0); }
pid_t getpgid(pid_t pid) { return (pid_t)CALL(SYS_GETGROUP, pid, 0, 0); }
pid_t getpgrp(void) { return getpgid(0); }

// Le noyau ne connaît que la console du programme : fd doit être cette console
pid_t tcgetpgrp(int fd)
{
    return isatty(fd) ? (pid_t)CALL(SYS_FOREGROUND, 0, 0, 0) : (pid_t)libc_fail(ENOTTY);
}

int tcsetpgrp(int fd, pid_t group)
{
    if (group <= 0)
        return (int)libc_fail(EINVAL);
    if (!isatty(fd))
        return (int)libc_fail(ENOTTY);
    return CALL(SYS_FOREGROUND, group, 0, 0) < 0 ? -1 : 0;     // le noyau rend le groupe
}

// ── Les utilisateurs ──
uid_t getuid(void) { return (uid_t)syscall(SYS_GETUID, 0, 0, 0); }
gid_t getgid(void) { return (gid_t)syscall(SYS_GETGID, 0, 0, 0); }
uid_t geteuid(void) { return (uid_t)syscall(SYS_GETEUID, 0, 0, 0); }
gid_t getegid(void) { return (gid_t)syscall(SYS_GETEGID, 0, 0, 0); }
int setuid(uid_t uid) { return (int)CALL(SYS_SETUID, uid, 0, 0); }
int setgid(gid_t gid) { return (int)CALL(SYS_SETGID, gid, 0, 0); }

// size 0 : seulement demander combien
int getgroups(int size, gid_t list[])
{
    gid_t all[MAX_GROUPS];
    long count = CALL(SYS_GETGROUPS, all, MAX_GROUPS, 0);
    if (count < 0)
        return -1;
    if (size == 0)
        return (int)count;
    if (size < count)
        return (int)libc_fail(EINVAL);
    memcpy(list, all, (size_t)count * sizeof(*all));
    return (int)count;
}

int setgroups(size_t count, const gid_t *list) { return (int)CALL(SYS_SETGROUPS, list, count, 0); }

// ── Le temps ──
int sleep_ms(long ms)
{
    libc_flush_before_waiting();
    return (int)CALL(SYS_SLEEP, ms, 0, 0);
}

unsigned sleep(unsigned seconds)
{
    long start = clock_us();
    if (sleep_ms((long)seconds * 1000) == 0)
        return 0;
    long slept = (clock_us() - start) / 1000000;
    return slept < seconds ? seconds - (unsigned)slept : 0;
}

int usleep(useconds_t microseconds) { return sleep_ms(((long)microseconds + 999) / 1000); }
long alarm_ms(long ms) { return CALL(SYS_ALARM, ms, 0, 0); }
long clock_us(void) { return syscall(SYS_CLOCK, 0, 0, 0); }

unsigned alarm(unsigned seconds)
{
    long left = alarm_ms((long)seconds * 1000);
    return left > 0 ? (unsigned)((left + 999) / 1000) : 0;
}

// ── La mémoire ──
void *sbrk(long change)
{
    static char *end;
    if (!end)
        end = (char *)syscall(SYS_BRK, 0, 0, 0);
    char *old = end, *new = end + change;
    if ((char *)syscall(SYS_BRK, (long)new, 0, 0) != new) {
        errno = ENOMEM;
        return (void *)-1;
    }
    end = new;
    return old;
}

// ── Le clavier, les consoles, le système ──
int read_key(void) { return read_key_ms(0); }

int read_key_ms(long ms)
{
    libc_flush_before_waiting();
    return (int)CALL(SYS_READ_KEY, READ_KEY_WAIT, ms, 0);
}

int ctrl_c_pressed(void) { return syscall(SYS_READ_KEY, READ_KEY_CTRL_C, 0, 0) == 1; }
int use_console(int number) { return (int)CALL(SYS_CONSOLE, CONSOLE_USE, number, 0); }
int show_console(int number) { return (int)CALL(SYS_CONSOLE, CONSOLE_SHOW, number, 0); }
int hang_up(void) { return (int)CALL(SYS_CONSOLE, CONSOLE_HANG_UP, 0, 0); }
int kernel(const char *command)
{
    libc_flush_all();                   // le noyau écrit lui-même : après ce qui attend
    return (int)CALL(SYS_KERNEL, command, 0, 0);
}

int power(long action)
{
    libc_flush_all();
    return (int)CALL(SYS_POWER, action, 0, 0);
}

int console_size(int fd, int *columns, int *rows)
{
    long size = CALL(SYS_CONSOLE_SIZE, fd, 0, 0);
    if (size < 0)
        return -1;
    *columns = (int)(size & 0xFFFF);
    *rows = (int)(size >> 16);
    return 0;
}

int console_cell_size(int fd, int *width, int *height)
{
    long size = CALL(SYS_CONSOLE_SIZE, fd, CONSOLE_SIZE_CELL, 0);
    if (size < 0)
        return -1;
    *width = (int)(size & 0xFFFF);
    *height = (int)(size >> 16);
    return 0;
}

int console_image(int fd, const void *pixels, int width, int height)
{
    libc_flush_all();                   // après le texte qui attend, et là où il mène
    return (int)libc_result(syscall6(SYS_CONSOLE_IMAGE, fd, (long)pixels, width, height, 0, 0));
}

int console_capture(int number, void *pixels, size_t size, int *width, int *height)
{
    libc_flush_all();                   // le texte qui attend doit être sur l'image
    long screen = CALL(SYS_CONSOLE_CAPTURE, number, pixels, size);
    if (screen < 0)
        return -1;
    *width = (int)(screen & 0xFFFF);
    *height = (int)(screen >> 16);
    return 0;
}
