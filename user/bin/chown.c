// chown : donne un fichier à un autre utilisateur ou à un autre groupe
//   chown anne f    chown anne:admin f    chown :admin f    -R : tout le dossier
// Seul root donne un fichier. Son propriétaire peut choisir entre ses propres groupes.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/text.h>
#include <denyx/users.h>

static uid_t uid = (uid_t)-1;          // -1 : ne pas changer
static gid_t gid = (gid_t)-1;

static int change(const char *path, const struct stat *info)
{
    (void)info;
    return chown(path, uid, gid) < 0 ? complain("chown", path, errno) : 0;
}

static int read_owner(char *text)       // « anne », « anne:admin » ou des numéros
{
    struct user u;
    long n;
    char *group = strchr(text, ':');
    if (group)
        *group++ = 0;
    if (*text && parse_number(text, &n) && n >= 0 && n < 0x7FFFFFFF)
        uid = (uid_t)n;
    else if (*text && find_user(text, &u)) {
        fprintf(stderr, "chown: %s: no such user\n", text);
        return 0;
    } else if (*text)
        uid = u.uid;
    if (group && parse_number(group, &n) && n >= 0 && n < 0x7FFFFFFF)
        gid = (gid_t)n;
    else if (group && find_group(group, &gid)) {
        fprintf(stderr, "chown: %s: no such group\n", group);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    int all = argc > 1 && strcmp(argv[1], "-R") == 0, result = 0;
    if (argc < 3 + all) {
        fprintf(stderr, "usage: chown [-R] USER FILE...   or USER:GROUP   or :GROUP\n");
        return 2;
    }
    if (!read_owner(argv[1 + all]))
        return 1;
    for (int i = 2 + all; i < argc; i++)
        result |= all ? for_all_files("chown", argv[i], change) : change(argv[i], 0);
    return result;
}
