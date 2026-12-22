// libc/src/libc.h : ce que les fichiers de la libc partagent entre eux
//
// Les programmes ne voient pas ce fichier : seulement include/.
#ifndef LIBC_H
#define LIBC_H

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/error_codes.h>
#include <denyx/system.h>
#include <denyx/text.h>

// Le noyau renvoie un nombre négatif en cas d'erreur (ERROR_...). Les fonctions de la
// libc le rangent dans errno (en positif) et renvoient -1, comme sous Unix.
static inline long libc_result(long result)
{
    if (result < 0 && result >= -4095) {
        errno = (int)-result;
        return -1;
    }
    return result;
}

// Pour une erreur trouvée par la libc elle-même : libc_fail(ENOMEM)
static inline long libc_fail(int error)
{
    errno = error;
    return -1;
}

// stdio.c : vide stdout avant d'attendre (lire, dormir, attendre un enfant, fork,
// exec), et tous les FILE à la fin du programme
void libc_flush_before_waiting(void);
void libc_flush_all(void);

// Copie le champ n° `index` (à partir de 0) d'une ligne « a:b:c » (users.c)
int libc_copy_field(const char *line, int index, char *to, size_t size);

#endif
