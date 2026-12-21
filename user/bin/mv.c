#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <denyx/system.h>
#include <denyx/text.h>

static int copy(const char *from, const char *to)
{
    static char buffer[32768];
    struct stat info;
    if (stat(from, &info) < 0)
        return complain("mv", from, errno);
    if (!S_ISREG(info.st_mode)) {
        fprintf(stderr, "mv: %s: only files can go to another disk\n", from);
        return 1;
    }
    int in = open(from, O_RDONLY);
    if (in < 0)
        return complain("mv", from, errno);
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (out < 0)
        return complain("mv", to, errno);
    ssize_t n, written = 0;
    while ((n = read(in, buffer, sizeof(buffer))) > 0
           && (written = write_all(out, buffer, (size_t)n)) >= 0)
        ;
    int error = errno;
    close(in);
    close(out);
    if (n < 0 || written < 0) {         // garder l'original, pas la moitié de copie
        unlink(to);
        return complain("mv", n < 0 ? from : to, error);
    }
    chown(to, info.st_uid, info.st_gid);    // seul root le peut : sinon, il est à nous
    chmod(to, info.st_mode & (geteuid() ? 0777u : 07777u));
    struct utimbuf times = { info.st_atime, info.st_mtime };
    utime(to, &times);
    return unlink(from) < 0 ? complain("mv", from, errno) : 0;
}

int main(int argc, char **argv)
{
    char path[PATH_MAX];
    int result = 0;
    if (argc < 3) {
        fprintf(stderr, "usage: mv FILE NEW_NAME   or   mv FILE... DIRECTORY\n");
        return 2;
    }
    const char *target = argv[argc - 1];
    struct stat info;
    int found = stat(target, &info) == 0, inside = found && S_ISDIR(info.st_mode);
    if (argc > 3 && !inside)
        return complain("mv", target, found ? ENOTDIR : errno);
    for (int i = 1; i < argc - 1; i++) {
        const char *to = target;
        if (inside) {
            if (snprintf(path, sizeof(path), "%s/%s", target, base_name(argv[i]))
                    >= (int)sizeof(path)) {
                result = complain("mv", argv[i], ENAMETOOLONG);
                continue;
            }
            to = path;
        }
        if (rename(argv[i], to) == 0)
            continue;
        if (errno == EXDEV)
            result |= copy(argv[i], to);
        else
            result = complain("mv", argv[i], errno);
    }
    return result;
}
