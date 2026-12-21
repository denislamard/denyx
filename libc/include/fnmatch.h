// fnmatch.h : un nom correspond-il à un motif du shell ?
//   *  n'importe quoi      ?  un caractère      [abc] [a-z] [!0-9]  un de ceux-là, aucun d'eux
//   \*  une vraie étoile
#ifndef _FNMATCH_H
#define _FNMATCH_H

#define FNM_NOMATCH  1          // ce que renvoie fnmatch quand ça ne correspond pas
#define FNM_NOESCAPE 1          // \ est un caractère ordinaire
#define FNM_PATHNAME 2          // * et ? ne passent pas les /
#define FNM_PERIOD   4          // un . au début doit être écrit

int fnmatch(const char *pattern, const char *name, int flags);     // 0 : correspond

#endif
