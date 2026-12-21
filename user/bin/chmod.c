// chmod : change les droits d'un fichier
//   chmod 755 f     trois chiffres : propriétaire, groupe, autres ; r vaut 4, w 2 et x 1
//   chmod u+x f     ou des lettres : u, g, o ou a (tous), puis + - =, puis r w x s t
//   chmod -R ...    et tout ce qu'il y a dans le dossier
//
// X donne x seulement aux dossiers, et aux fichiers que quelqu'un peut déjà lancer.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <denyx/text.h>

static const char *wanted;

// Renvoie les droits demandés, ou -1 si l'on ne comprend pas
static int new_mode(const char *text, unsigned mode, int directory)
{
    if (*text >= '0' && *text <= '7') {
        unsigned value = 0;
        for (; *text >= '0' && *text <= '7'; text++)
            if ((value = value * 8 + (unsigned)(*text - '0')) > 07777)
                return -1;
        return *text ? -1 : (int)value;
    }
    for (;;) {                                  // u+x,go-w
        unsigned who = 0, what = 0;
        for (; *text && strchr("ugoa", *text); text++)
            who |= *text == 'u' ? 04700 : *text == 'g' ? 02070 : *text == 'o' ? 01007 : 07777;
        char how = *text;
        if (how != '+' && how != '-' && how != '=')
            return -1;
        // Sans lettre : tout le monde, mais pas ce que umask interdit de donner
        unsigned mask = umask(0);
        umask(mask);
        if (!who)
            who = 07777 & ~mask;
        for (text++; *text && strchr("rwxXst", *text); text++)
            what |= *text == 'r' ? 0444 : *text == 'w' ? 0222 : *text == 'x' ? 0111
                  : *text == 's' ? 06000 : *text == 't' ? 01000
                  : directory || mode & 0111 ? 0111 : 0;
        if (what & 01000)
            who |= 01000;
        mode = how == '+' ? mode | (what & who) : how == '-' ? mode & ~(what & who)
             : (mode & ~who) | (what & who);
        if (!*text)
            return (int)mode;
        if (*text++ != ',')
            return -1;
    }
}

static int change(const char *path, const struct stat *info)
{
    mode_t mode = (mode_t)new_mode(wanted, info->st_mode & 07777, S_ISDIR(info->st_mode));
    return chmod(path, mode) < 0 ? complain("chmod", path, errno) : 0;
}

int main(int argc, char **argv)
{
    int all = argc > 1 && strcmp(argv[1], "-R") == 0, result = 0;
    if (argc < 3 + all || new_mode(wanted = argv[1 + all], 0, 0) < 0) {
        fprintf(stderr, "usage: chmod [-R] RIGHTS FILE...   RIGHTS is like 644, 755, u+x or go-w\n");
        return 2;
    }
    for (int i = 2 + all; i < argc; i++) {
        struct stat info;
        result |= stat(argv[i], &info) < 0 ? complain("chmod", argv[i], errno)
                : all ? for_all_files("chmod", argv[i], change) : change(argv[i], &info);
    }
    return result;
}
