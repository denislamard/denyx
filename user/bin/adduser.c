// adduser : crée un utilisateur, avec son groupe et son dossier
//   adduser anne               puis passwd anne, pour son mot de passe
//   adduser -f 'Anne B.' anne  avec son nom complet
//   adduser -d anne            l'enlève, mais garde son dossier
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <denyx/text.h>
#include <denyx/users.h>

// Enlève ce nom de « admin:x:10:anne,denis »
// Ces fonctions renvoient 0, ou -1 avec la raison dans errno
static int leave_group(const char *group, gid_t gid, const char *name)
{
    char members[384], line[512];
    if (find_field("/etc/group", group, 3, members, sizeof(members)) < 0)
        return -1;
    int n = snprintf(line, sizeof(line), "%s:x:%u:", group, gid), start = n;
    for (char *m = members, *next; m; m = next) {
        if ((next = strchr(m, ',')))
            *next++ = 0;
        if (strcmp(m, name))
            n += snprintf(line + n, sizeof(line) - (size_t)n, n > start ? ",%s" : "%s", m);
    }
    return change_user_line("/etc/group", group, line);
}

static int drop(const char *name)
{
    struct user u;
    gid_t groups[MAX_GROUPS];
    if (find_user(name, &u) < 0)
        return -1;
    if (!u.uid) {                       // plus personne ne pourrait rien réparer
        errno = EPERM;
        return -1;
    }
    for (int count = groups_of(&u, groups); count--; )
        if (leave_group(group_name(groups[count]), groups[count], name) < 0)
            return -1;
    const char *const files[] = { "/etc/passwd", "/etc/shadow", "/etc/group" };
    for (int i = 0; i < 3; i++)
        if (change_user_line(files[i], name, 0) < 0)
            return -1;
    return 0;
}

int main(int argc, char **argv)
{
    const char *full_name = "";
    int option, remove = 0;
    while ((option = getopt(argc, argv, "df:")) != -1)
        if (option == 'd')
            remove = 1;
        else if (option == 'f' && !strchr(optarg, ':') && !strchr(optarg, '\n')
                 && strlen(optarg) < 64)
            full_name = optarg;
        else
            argc = 0;
    if (argc - optind != 1) {
        fprintf(stderr, "usage: adduser [-f 'FULL NAME'] NAME   or   adduser -d NAME (removes it)\n");
        return 2;
    }
    const char *name = argv[optind];
    if (geteuid())
        return complain("adduser", name, EPERM);
    if (!is_user_name(name)) {
        fprintf(stderr, "adduser: %s: only a-z, then also 0-9, - and _\n", name);
        return 1;
    }
    struct user u;
    int had_account = find_user(name, &u) == 0, error = 0;
    if (lock_users() < 0)
        error = errno;
    else {
        if ((remove ? drop(name) : add_user(name, full_name)) < 0)
            error = errno;
        unlock_users();
    }
    if (error == EEXIST && find_user(name, &u) == 0 && !had_account) {
        printf("%s already exists: it is not given to %s.\n", u.home, name);
        error = 0;
    }
    if (error)
        return complain("adduser", name, error);
    if (remove)
        printf("%s is removed. The files in /home/%s are still there.\n", name, name);
    else
        printf("%s is ready. Now choose a password: passwd %s\n", name, name);
    return 0;
}
