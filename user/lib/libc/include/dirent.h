// dirent.h : lire un dossier
//
//   DIR *d = opendir("/etc");
//   struct dirent *e;
//   while ((e = readdir(d)))
//       printf("%s\n", e->d_name);
//   closedir(d);
#ifndef _DIRENT_H
#define _DIRENT_H

#include <sys/types.h>

#define DT_UNKNOWN 0
#define DT_FIFO    1            // un tube
#define DT_CHR     2            // un périphérique
#define DT_DIR     4            // un dossier
#define DT_REG     8            // un fichier ordinaire
#define DT_SOCK    12

struct dirent {
    ino_t d_ino;                // 0 : denyx ne le donne pas ici (voir stat)
    unsigned char d_type;       // DT_...
    char d_name[256];
};

typedef struct directory DIR;
DIR *opendir(const char *path);
struct dirent *readdir(DIR *d);         // 0 à la fin (errno inchangé) ou en cas d'erreur
int closedir(DIR *d);
int dirfd(DIR *d);

#endif
