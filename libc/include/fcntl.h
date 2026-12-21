// fcntl.h : ouvrir un fichier
#ifndef _FCNTL_H
#define _FCNTL_H

#include <sys/types.h>

// Les valeurs de Linux, les mêmes que OPEN_... dans common/syscall.h
#define O_RDONLY    0           // lire
#define O_WRONLY    1           // écrire
#define O_RDWR      2           // les deux
#define O_ACCMODE   3
#define O_CREAT     0x40        // le créer s'il n'existe pas, avec les droits `mode`
#define O_EXCL      0x80        // avec O_CREAT : échouer s'il existe déjà
#define O_TRUNC     0x200       // le vider
#define O_APPEND    0x400       // toujours écrire à la fin

// mode : seulement avec O_CREAT, les droits du nouveau fichier (0644...), dont umask
// enlève encore une partie. Sans lui : 0666.
int open(const char *path, int flags, ...);
int creat(const char *path, mode_t mode);       // open(path, O_WRONLY | O_CREAT | O_TRUNC, mode)

#endif
