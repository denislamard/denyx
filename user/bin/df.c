// df : la place libre sur les disques
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <denyx/system.h>
#include <denyx/text.h>

static int show(const char *path)
{
    struct disk_info info;
    char total[24], used[24], left[24];
    if (disk_info(path, &info) < 0)
        return -1;
    size_text(total, sizeof(total), info.total);
    size_text(used, sizeof(used), info.total - info.free);
    size_text(left, sizeof(left), info.free);
    printf("%-10s %9s %9s %9s %4lu%%  %s\n", info.device, total, used, left,
           info.total ? (info.total - info.free) * 100 / info.total : 0, path);
    return 0;
}

int main(int argc, char **argv)
{
    int result = 0;
    printf("%-10s %9s %9s %9s %5s  %s\n", "DISK", "SIZE", "USED", "FREE", "USED", "PATH");
    for (int i = 1; i < argc; i++) {
        int failed = show(argv[i]) < 0;
        if (failed && errno == EINVAL)
            fprintf(stderr, "df: %s: not on a disk\n", argv[i]);
        else if (failed)
            complain("df", argv[i], errno);
        result |= failed;
    }
    if (argc > 1)
        return result;
    // « ext2 on / » : ceux qui sont en mémoire ou inventés n'ont pas de place à montrer
    char *line = 0;
    size_t room = 0;
    FILE *f = fopen("/proc/mounts", "r");
    if (!f)
        return complain("df", "/proc/mounts", errno);
    while (getline(&line, &room, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        char *on = strstr(line, " on /");
        if (on)
            show(on + 4);
    }
    free(line);
    fclose(f);
    return 0;
}
