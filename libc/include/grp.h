// grp.h : les groupes d'utilisateurs, lus dans /etc/group
//   admin:x:10:denis,alice
#ifndef _GRP_H
#define _GRP_H

#include <stddef.h>
#include <sys/types.h>

struct group {
    char *gr_name;
    char *gr_passwd;
    gid_t gr_gid;
    char **gr_mem;                      // ses membres, terminés par 0
};

// 0 s'il n'existe pas. Le résultat est écrasé au prochain appel.
struct group *getgrnam(const char *name);
struct group *getgrgid(gid_t gid);
int setgroups(size_t count, const gid_t *list);     // root seulement

#endif
