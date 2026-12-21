// id : qui je suis, ou qui est cet utilisateur. -u, -g : seulement le numéro ; -n : le nom
#include <stdio.h>
#include <unistd.h>
#include <denyx/users.h>

int main(int argc, char **argv)
{
    gid_t groups[MAX_GROUPS], gid = getegid();
    uid_t uid = geteuid();
    int option, only = 0, name = 0, count;
    while ((option = getopt(argc, argv, "ugn")) != -1) {
        if (option == '?') {
            fprintf(stderr, "usage: id [-u or -g] [-n] [NAME]\n");
            return 2;
        }
        name |= option == 'n';
        only = option == 'n' ? only : option;
    }
    if (optind < argc) {
        struct user u;
        if (find_user(argv[optind], &u) < 0) {
            fprintf(stderr, "id: %s: no such user\n", argv[optind]);
            return 1;
        }
        uid = u.uid;
        gid = u.gid;
        count = groups_of(&u, groups);
    } else
        count = getgroups(MAX_GROUPS, groups);
    if (only && name)
        printf("%s\n", only == 'u' ? user_name(uid) : group_name(gid));
    else if (only)
        printf("%u\n", only == 'u' ? uid : gid);
    else {
        printf("uid=%u(%s)", uid, user_name(uid));
        printf(" gid=%u(%s) groups=%u(%s)", gid, group_name(gid), gid, group_name(gid));
        for (int i = 0; i < count; i++)
            if (groups[i] != gid)
                printf(",%u(%s)", groups[i], group_name(groups[i]));
        printf("\n");
    }
    return 0;
}
