// pwd.h : les utilisateurs, lus dans /etc/passwd
//   denis:x:1000:1000:Denis:/home/denis:/bin/sh
#ifndef _PWD_H
#define _PWD_H

#include <sys/types.h>

struct passwd {
    char *pw_name;
    char *pw_passwd;                    // « x » : le vrai est dans /etc/shadow
    uid_t pw_uid;
    gid_t pw_gid;                       // son groupe principal
    char *pw_gecos;                     // son nom complet
    char *pw_dir;                       // son dossier
    char *pw_shell;
};

// 0 s'il n'existe pas. Le résultat est écrasé au prochain appel.
struct passwd *getpwnam(const char *name);
struct passwd *getpwuid(uid_t uid);

#endif
