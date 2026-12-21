#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <denyx/text.h>
#include <denyx/users.h>

static void show_time(const char *what, time_t seconds)
{
    char text[64];
    if (!seconds)
        return;
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S %Z", localtime(&seconds));
    printf("%s%s\n", what, text);
}

static const char *type_of(mode_t mode)
{
    return S_ISDIR(mode) ? "directory" : S_ISCHR(mode) ? "device" : S_ISFIFO(mode) ? "pipe"
         : "file";
}

int main(int argc, char **argv)
{
    int result = 0;
    if (argc < 2) {
        fprintf(stderr, "usage: stat FILE...\n");
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        struct stat info;
        if (stat(argv[i], &info) < 0) {
            result = complain("stat", argv[i], errno);
            continue;
        }
        mode_t rights = info.st_mode & 07777;
        printf("%s\n", argv[i]);
        printf("  type      %s\n", type_of(info.st_mode));
        printf("  size      %ld bytes, %ld on the disk\n", info.st_size, info.st_blocks * 512);
        printf("  owner     %s (%u)", user_name(info.st_uid), info.st_uid);
        printf(", group %s (%u)\n", group_name(info.st_gid), info.st_gid);
        printf("  rights    ");
        if (rights >> 9)                // setuid, setgid, sticky : voir chmod
            printf("%u", rights >> 9);
        printf("%u%u%u\n", rights >> 6 & 7, rights >> 3 & 7, rights & 7);
        printf("  number    %lu, names: %lu\n", info.st_ino, info.st_nlink);
        show_time("  modified  ", info.st_mtime);
        show_time("  changed   ", info.st_ctime);
    }
    return result;
}
