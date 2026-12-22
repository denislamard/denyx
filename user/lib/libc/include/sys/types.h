// sys/types.h : les types des appels système
#ifndef _SYS_TYPES_H
#define _SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef long ssize_t;                   // une taille, ou -1
typedef long off_t;                     // une position dans un fichier
typedef int pid_t;                      // un processus, ou un groupe
typedef unsigned uid_t;                 // un utilisateur
typedef unsigned gid_t;                 // un groupe d'utilisateurs
typedef unsigned mode_t;                // des droits : 0755...
typedef long time_t;                    // des secondes depuis 1970, en UTC
typedef long suseconds_t;               // des microsecondes
typedef unsigned useconds_t;
typedef long clock_t;
typedef unsigned long dev_t;
typedef unsigned long ino_t;            // le numéro d'un fichier sur son disque
typedef unsigned long nlink_t;
typedef long blksize_t;
typedef long blkcnt_t;

#endif
