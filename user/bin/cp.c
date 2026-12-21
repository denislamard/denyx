#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    static char buffer[32768], path[PATH_MAX];
    if (argc != 3) {
        fprintf(stderr, "usage: cp FILE COPY\n");
        return 2;
    }
    const char *from = argv[1], *to = argv[2];
    struct stat info;
    if (stat(from, &info) < 0)
        return complain("cp", from, errno);
    if (S_ISDIR(info.st_mode))
        return complain("cp", from, EISDIR);
    mode_t mode = info.st_mode & 0777;
    if (stat(to, &info) == 0 && S_ISDIR(info.st_mode)) {
        if (snprintf(path, sizeof(path), "%s/%s", to, base_name(from)) >= (int)sizeof(path))
            return complain("cp", to, ENAMETOOLONG);
        to = path;
    }
    if (same_file(from, to)) {          // l'ouvrir pour écrire le viderait
        fprintf(stderr, "cp: %s and %s are the same file\n", from, to);
        return 1;
    }
    int in = open(from, O_RDONLY);
    if (in < 0)
        return complain("cp", from, errno);
    // Une copie de programme reste un programme : les droits de l'original, moins
    // ceux de umask, pour un fichier neuf
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0)
        return complain("cp", to, errno);
    ssize_t n;
    while ((n = read(in, buffer, sizeof(buffer))) > 0)
        if (write_all(out, buffer, (size_t)n) < 0)
            return complain("cp", to, errno);
    return n < 0 ? complain("cp", from, errno) : 0;
}
