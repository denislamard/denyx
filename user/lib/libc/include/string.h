// string.h : la mémoire et les textes terminés par 0
#ifndef _STRING_H
#define _STRING_H

#include <stddef.h>

void *memcpy(void *to, const void *from, size_t n);
void *memmove(void *to, const void *from, size_t n);    // les zones peuvent se recouvrir
void *memset(void *to, int byte, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *memchr(const void *s, int byte, size_t n);

size_t strlen(const char *s);
size_t strnlen(const char *s, size_t most);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *to, const char *from);
char *strncpy(char *to, const char *from, size_t n);    // complète avec des 0, mais n'en met pas toujours un
// Comme strcpy et strncpy, mais rendent la fin de ce qui est écrit : pratique pour enchaîner
char *stpcpy(char *to, const char *from);
char *stpncpy(char *to, const char *from, size_t n);
// L'ordre alphabétique de la locale (ici « C » : celui de strcmp), et la forme à comparer
int strcoll(const char *a, const char *b);
size_t strxfrm(char *to, const char *from, size_t size);
char *strcat(char *to, const char *from);
char *strncat(char *to, const char *from, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);                    // le dernier
char *strstr(const char *s, const char *wanted);
size_t strspn(const char *s, const char *accepted);     // combien au début sont parmi eux
size_t strcspn(const char *s, const char *rejected);    // combien au début n'en sont pas
char *strpbrk(const char *s, const char *wanted);
char *strtok(char *s, const char *separators);          // les mots, un par appel
char *strtok_r(char *s, const char *separators, char **rest);
char *strdup(const char *s);                            // copie avec malloc
char *strndup(const char *s, size_t most);
char *strerror(int error);                              // le texte d'un numéro d'errno
char *strsignal(int signal);                            // celui d'un signal

#endif
