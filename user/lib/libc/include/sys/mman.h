// sys/mman.h : demander une zone de mémoire, vide ou remplie par un fichier
#ifndef _SYS_MMAN_H
#define _SYS_MMAN_H

#include <sys/types.h>

// Les droits sur la zone
#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

// Écrits exactement comme dans common/syscall.h, ce qui permet d'inclure les deux
#define MAP_SHARED 1                // ce qu'on écrit est vu par les autres, et le fichier
#define MAP_PRIVATE 2               // on écrit dans sa propre copie
#define MAP_FIXED 0x10              // à cette adresse exactement
#define MAP_ANONYMOUS 0x20          // sans fichier
#define MAP_ANON MAP_ANONYMOUS
#define MAP_FAILED ((void *)-1)     // ce que mmap renvoie en cas d'échec

// address 0 : au choix du noyau. fd et offset : le fichier, si ce n'est pas MAP_ANONYMOUS.
void *mmap(void *address, size_t size, int rights, int kind, int fd, off_t offset);
int munmap(void *address, size_t size);
int mprotect(void *address, size_t size, int rights);
int msync(void *address, size_t size, int flags);   // écrit dans le fichier ce qui a changé
#define MS_SYNC 4

#endif
