// ls : liste des dossiers, le dossier courant par défaut
//   -l   droits, nombre de noms, propriétaire, groupe, taille et date de modification
//   -a   aussi ceux qui commencent par un point
//   -d   le dossier lui-même, pas ce qu'il contient
// Les dossiers sont en bleu et les programmes en vert, comme sous Linux. Un programme
// est un fichier qu'on a le droit de lancer : il a au moins un « x » dans ses droits.
// Pas de couleur vers un tube ou un fichier : un autre programme y trouverait ses codes.
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

#define DIRECTORY_COLOR "\033[1;34m"     // gras, bleu
#define PROGRAM_COLOR   "\033[1;32m"     // gras, vert
#define NO_COLOR        "\033[0m"

static int show_hidden, show_details, only_itself, use_colors;

static void show_directory(const char *name)
{
    size_t n = strlen(name);
    printf("%s%s%s%s\n", use_colors ? DIRECTORY_COLOR : "", name,
           use_colors ? NO_COLOR : "", n && name[n - 1] == '/' ? "" : "/");
}

// 0111 : le x du propriétaire, celui du groupe et celui des autres
static int is_program(mode_t mode)
{
    return use_colors && S_ISREG(mode) && (mode & 0111);
}

static char type_letter(mode_t mode)
{
    return S_ISDIR(mode) ? 'd' : S_ISCHR(mode) ? 'c' : S_ISFIFO(mode) ? 'p' : '-';
}

static void show(const char *name, const struct stat *info)
{
    if (show_details) {
        char rights[11] = "-rwxrwxrwx", date[32] = "-";
        for (int i = 0; i < 9; i++)
            if (!(info->st_mode >> (8 - i) & 1))
                rights[i + 1] = '-';
        if (info->st_mode & S_ISUID)    // à la place du x : s, ou S s'il n'y a pas de x
            rights[3] = rights[3] == 'x' ? 's' : 'S';
        if (info->st_mode & S_ISGID)
            rights[6] = rights[6] == 'x' ? 's' : 'S';
        if (info->st_mode & S_ISVTX)
            rights[9] = rights[9] == 'x' ? 't' : 'T';
        rights[0] = type_letter(info->st_mode);
        if (info->st_mtime)
            strftime(date, sizeof(date), "%Y-%m-%d %H:%M", localtime(&info->st_mtime));
        printf("%s %3lu %-8s ", rights, info->st_nlink, user_name(info->st_uid));
        printf("%-8s %10ld  %16s  ", group_name(info->st_gid), info->st_size, date);
        if (S_ISDIR(info->st_mode))
            show_directory(name);
        else if (is_program(info->st_mode))
            printf(PROGRAM_COLOR "%s" NO_COLOR "\n", name);
        else
            printf("%s\n", name);
    } else if (is_program(info->st_mode))   // les espaces après le nom restent invisibles
        printf("  " PROGRAM_COLOR "%-28s" NO_COLOR " %10ld\n", name, info->st_size);
    else if (S_ISREG(info->st_mode))
        printf("  %-28s %10ld\n", name, info->st_size);
    else if (S_ISDIR(info->st_mode)) {
        printf("  ");
        show_directory(name);
    } else
        printf("  %-28s %10s\n", name, S_ISFIFO(info->st_mode) ? "pipe" : "device");
}

static int show_path(const char *path)
{
    struct stat info;
    if (stat(path, &info) < 0)
        return complain("ls", path, errno);
    if (!S_ISDIR(info.st_mode) || only_itself) {
        show(path, &info);
        return 0;
    }
    DIR *d = opendir(path);
    if (!d)
        return complain("ls", path, errno);
    struct dirent *e;
    const char **names = 0;
    size_t count = 0, room = 0;
    errno = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && !show_hidden)
            continue;
        if (count == room) {
            const char **more = realloc(names, (room = 2 * room + 64) * sizeof(*more));
            if (!more)
                return complain("ls", path, ENOMEM);
            names = more;
        }
        if (!(names[count++] = strdup(e->d_name)))
            return complain("ls", path, ENOMEM);
        errno = 0;
    }
    int error = errno;
    closedir(d);
    sort(names, count, strcmp);
    for (size_t i = 0; i < count; i++) {
        char full[PATH_MAX + NAME_MAX + 1];
        snprintf(full, sizeof(full), "%s/%s", path, names[i]);
        if (stat(full, &info) == 0)
            show(names[i], &info);
        else
            complain("ls", full, errno);
        free((char *)names[i]);
    }
    free(names);
    return error ? complain("ls", path, error) : 0;
}

int main(int argc, char **argv)
{
    int option, result = 0, columns, rows;
    use_colors = console_size(1, &columns, &rows) == 0;
    while ((option = getopt(argc, argv, "lad")) != -1)
        if (option == 'l')
            show_details = 1;
        else if (option == 'a')
            show_hidden = 1;
        else if (option == 'd')
            only_itself = 1;
        else {
            fprintf(stderr, "usage: ls [-l] [-a] [-d] [PATH...]\n");
            return 2;
        }
    if (optind == argc)
        return show_path(".");
    for (int i = optind; i < argc; i++) {
        if (argc - optind > 1)
            printf("%s:\n", argv[i]);
        result |= show_path(argv[i]);
    }
    return result;
}
