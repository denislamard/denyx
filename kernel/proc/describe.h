// kernel/proc/describe.h : raconter un processus, pour /proc/<pid>
#ifndef DESCRIBE_H
#define DESCRIBE_H

#include <stdint.h>

// Le numéro du processus n° `index` de la liste, ou 0 à la fin
uint32_t process_number(uint64_t index);
// Renvoient 0 s'il n'existe pas ou s'il est fini
int process_owner(uint32_t pid, uint32_t *uid, uint32_t *gid);
int describe_status(uint32_t pid, char *text, int size);    // la longueur du texte
int describe_command(uint32_t pid, char *text, int size);
int describe_directory(uint32_t pid, char *text, int size);
int describe_memory(uint32_t pid, char *text, int size);
int describe_files(uint32_t pid, char *text, int size);

#endif
