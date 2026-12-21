// kernel/proc/identity.c : changer d'utilisateur
#include "proc/identity.h"
#include "fs/errors.h"

int identity_in_group(const struct identity *i, uint32_t gid)
{
    if (i->gid == gid)
        return 1;
    for (int k = 0; k < i->group_count; k++)
        if (i->groups[k] == gid)
            return 1;
    return 0;
}

// root devient qui il veut, et ne peut plus revenir. Un programme setuid peut
// seulement reprendre l'identité de celui qui l'a lancé.
int identity_set_user(uint32_t uid)
{
    struct identity *i = identity_current();
    if (i->uid == 0)
        i->real_uid = uid;
    else if (uid != i->real_uid && uid != i->uid)
        return ERROR_NOT_PERMITTED;
    i->uid = uid;
    return 0;
}

int identity_set_group(uint32_t gid)
{
    struct identity *i = identity_current();
    if (i->uid == 0)
        i->real_gid = gid;
    else if (gid != i->real_gid && gid != i->gid)
        return ERROR_NOT_PERMITTED;
    i->gid = gid;
    return 0;
}

int identity_set_groups(const uint32_t *groups, int count)
{
    struct identity *i = identity_current();
    if (i->uid)
        return ERROR_NOT_PERMITTED;
    for (int k = 0; k < count; k++)
        i->groups[k] = groups[k];
    i->group_count = count;
    return 0;
}
