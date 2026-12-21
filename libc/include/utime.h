// utime.h : changer la date d'un fichier
#ifndef _UTIME_H
#define _UTIME_H

#include <sys/types.h>

struct utimbuf {
    time_t actime;                      // dernière lecture : denyx ne la garde pas
    time_t modtime;                     // dernière modification
};

int utime(const char *path, const struct utimbuf *times);  // times 0 : maintenant

#endif
