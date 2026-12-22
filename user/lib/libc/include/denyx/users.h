// denyx/users.h : les comptes, pour login, su, passwd, adduser, id...
//
//   /etc/passwd   nom:x:numéro:groupe:nom complet:dossier:shell
//   /etc/group    nom:x:numéro:membre,membre
//   /etc/shadow   nom:empreinte du mot de passe        (lisible par root seulement)
// <pwd.h> et <grp.h> lisent les deux premiers à la manière standard. Ces fonctions-ci
// renvoient -1 et errno en cas d'échec.
#ifndef _DENYX_USERS_H
#define _DENYX_USERS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define USER_NAME_SIZE 32
#define MAX_GROUPS 16                               // en plus du groupe principal
struct user {
    uid_t uid;
    gid_t gid;                                      // son groupe principal
    char name[USER_NAME_SIZE], full_name[64], home[128], shell[128];
};
int find_user(const char *name, struct user *u);
int find_user_number(uid_t uid, struct user *u);
int find_group(const char *name, gid_t *gid);
const char *user_name(uid_t uid);                   // ou le numéro, s'il n'a pas de nom
const char *group_name(gid_t gid);
int groups_of(const struct user *u, gid_t groups[MAX_GROUPS]);  // les autres ; combien
int user_in_group(uid_t uid, const char *group);    // 1 s'il en est
int become_user(const struct user *u);              // et prépare son environnement

// Pour les programmes de root : passwd, adduser...
void protect_files(void);                           // au début d'un programme setuid
int lock_users(void);
void unlock_users(void);

// Créer un compte. À appeler entre lock_users et unlock_users
#define FIRST_USER 1000                             // avant : réservé au système
int is_user_name(const char *s);                    // 1 si ce nom est permis
int add_user(const char *name, const char *full_name);      // sans mot de passe
int join_group(const char *group, const char *name);
// Remplace la ligne de ce nom, l'ajoute, ou l'enlève si `line` vaut 0
int change_user_line(const char *path, const char *name, const char *line);
// Le champ n° `index` (0 = le nom) de la ligne de ce nom
int find_field(const char *path, const char *name, int index, char *to, size_t size);

// Les mots de passe
#define PASSWORD_HASH_SIZE 80
#define SHORTEST_PASSWORD 4
int check_password(const char *name, const char *password);     // 1 si c'est le bon
int set_password(const char *name, const char *password);
int hash_password(const char *password, char text[PASSWORD_HASH_SIZE]);
int read_secret(const char *question, char *answer, size_t size);   // sans rien afficher

struct sha256 {
    uint32_t state[8];
    uint64_t size;
    uint8_t waiting[64];
};
void sha256_start(struct sha256 *s);
void sha256_add(struct sha256 *s, const void *data, size_t size);
void sha256_end(struct sha256 *s, uint8_t digest[32]);

#endif
