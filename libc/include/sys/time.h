// sys/time.h : l'heure à la microseconde, et les délais des sockets
#ifndef _SYS_TIME_H
#define _SYS_TIME_H

#include <sys/types.h>

struct timeval {
    time_t tv_sec;
    suseconds_t tv_usec;                // microsecondes
};

int gettimeofday(struct timeval *t, void *zone);    // zone : toujours 0

#endif
