// kernel/fs/rights.c : qui a le droit de faire quoi d'un fichier
#include "fs/rights.h"
#include "drivers/rtc.h"
#include "proc/identity.h"

int rights_check(struct node *n, int wanted)
{
    const struct identity *me = identity_current();
    if (!me->uid && (n->type == NODE_DIRECTORY || !(wanted & RIGHT_EXECUTE)))
        return 0;
    struct file_info info;
    vfs_node_info(n, &info);
    if (!me->uid)                   // même root ne lance que ce qui est un programme
        return info.mode & 0111 ? 0 : ERROR_DENIED;
    // Un seul des trois compte : le propriétaire n'a pas les droits des autres en plus
    int shift = info.uid == me->uid ? 6 : identity_in_group(me, info.gid) ? 3 : 0;
    return wanted & ~(info.mode >> shift) ? ERROR_DENIED : 0;
}

int rights_check_owner(struct node *n)
{
    const struct identity *me = identity_current();
    struct file_info info;
    if (!me->uid)
        return 0;
    vfs_node_info(n, &info);
    return info.uid == me->uid ? 0 : ERROR_NOT_PERMITTED;
}

// Dans un dossier comme /tmp (MODE_STICKY), tout le monde peut créer, mais on n'efface
// que ce qui est à soi
int rights_check_remove(struct node *directory, struct node *n)
{
    struct file_info info;
    int error = rights_check(directory, RIGHT_WRITE | RIGHT_EXECUTE);
    if (error)
        return error;
    vfs_node_info(directory, &info);
    return info.mode & MODE_STICKY && rights_check_owner(directory) ? rights_check_owner(n) : 0;
}

static int change(struct node *n, const struct file_info *info, int what)
{
    return n->operations->change ? n->operations->change(n, info, what) : ERROR_READ_ONLY;
}

int rights_set_mode(struct node *n, uint32_t mode)
{
    struct file_info info;
    int error = rights_check_owner(n);
    if (error)
        return error;
    vfs_node_info(n, &info);
    info.mode = mode & 07777;
    // Sinon, on pourrait faire un programme qui agit au nom d'un groupe dont on n'est pas
    if (identity_current()->uid && !identity_in_group(identity_current(), info.gid))
        info.mode &= ~(uint32_t)MODE_SET_GROUP;
    return change(n, &info, CHANGE_MODE);
}

int rights_set_owner(struct node *n, uint32_t uid, uint32_t gid)
{
    const struct identity *me = identity_current();
    struct file_info info;
    vfs_node_info(n, &info);
    if (uid == KEEP_OWNER)
        uid = info.uid;
    if (gid == KEEP_OWNER)
        gid = info.gid;
    // Seul root donne un fichier. Son propriétaire choisit entre ses propres groupes.
    if (me->uid && (uid != info.uid || me->uid != info.uid || !identity_in_group(me, gid)))
        return ERROR_NOT_PERMITTED;
    info.uid = uid;
    info.gid = gid;
    if (n->type == NODE_FILE)       // un programme setuid ne l'est que pour son auteur
        info.mode &= ~(uint32_t)(MODE_SET_USER | MODE_SET_GROUP);
    return change(n, &info, CHANGE_OWNER | CHANGE_MODE);
}

int rights_set_time(struct node *n, uint32_t seconds)
{
    struct file_info info;
    // Mettre « maintenant » revient à écrire dedans
    int error = rights_check_owner(n);
    if (error && !seconds)
        error = rights_check(n, RIGHT_WRITE);
    info.modify_time = seconds ? seconds : time_now();
    return error ? error : change(n, &info, CHANGE_TIME);
}
