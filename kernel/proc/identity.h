// kernel/proc/identity.h : au nom de qui un programme agit
//
// Le noyau ne connaît que des numéros. Les noms sont dans /etc/passwd et /etc/group,
// que seuls les programmes lisent. L'utilisateur 0, « root », a tous les droits.
#ifndef IDENTITY_H
#define IDENTITY_H

#include <stdint.h>

#include "syscall.h"

struct identity {
    uint32_t uid, gid;              // ceux qui comptent pour les droits
    // Ceux de qui l'a lancé. Ils ne diffèrent que dans un programme « setuid » comme su,
    // qui agit au nom du propriétaire de son fichier.
    uint32_t real_uid, real_gid;
    uint32_t groups[MAX_GROUPS];    // les autres groupes dont il est membre
    int group_count;
    uint32_t umask;                 // droits à retirer aux fichiers qu'il crée
};

// Celle du programme en cours, ou root pour le noyau lui-même (process.c)
struct identity *identity_current(void);
int identity_in_group(const struct identity *i, uint32_t gid);

// Les appels système du même nom
int identity_set_user(uint32_t uid);
int identity_set_group(uint32_t gid);
int identity_set_groups(const uint32_t *groups, int count);

#endif
