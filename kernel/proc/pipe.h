// kernel/proc/pipe.h : les tubes, entre deux programmes
#ifndef PIPE_H
#define PIPE_H

#include "fs/file.h"

// Ouvre un tube : ce qu'on écrit dans fds[1] se lit dans fds[0]
int pipe_open(struct file_table *t, int fds[2]);

#endif
