// denyx/text.h : des outils pour les programmes de /bin, propres à denyx
#ifndef _DENYX_TEXT_H
#define _DENYX_TEXT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

// « programme: sujet: raison », sur stderr. error : un numéro d'errno. Renvoie 1, ce
// qui permet d'écrire « return complain("cat", path, errno); ».
int complain(const char *program, const char *subject, int error);

int parse_number(const char *s, long *value);       // 0 si ce n'est pas un nombre entier
const char *base_name(const char *path);            // après le dernier « / », sans rien changer
void size_text(char *text, size_t size, uint64_t bytes);    // « 1.5 MB »

// L'UTF-8 : un caractère prend de 1 à 4 octets
uint32_t next_character(const char **s);            // et avance ; un octet isolé tel quel
size_t put_character(uint32_t c, char bytes[4]);    // renvoie combien d'octets

// Trie sans déranger l'ordre de ceux qui sont égaux (qsort peut le faire). 0 s'il manque
// de la mémoire.
int sort(const char **list, size_t count, int (*compare)(const char *, const char *));

const char *signal_name(int number);                // « TERM », 0 s'il n'a pas de nom
int signal_number(const char *text);                // de « TERM », « SIGTERM » ou « 15 » ; ou -1

// Appelle `work` pour chaque fichier ouvert, ou pour l'entrée s'il n'y en a pas (ou
// pour « - »). Les erreurs d'ouverture et de lecture sont affichées. Renvoie 0 si tout
// s'est bien passé.
int for_each_file(const char *program, char **paths, int (*work)(FILE *f, const char *name));

// Appelle `work` pour ce fichier, et pour tout ce que contient ce dossier
int for_all_files(const char *program, const char *path,
                  int (*work)(const char *path, const struct stat *s));

// Chercher dans une ligne, pour grep, less et edit :
//   .  un caractère     [a-z]  [^0-9]  un de ceux-là, aucun d'eux
//   ^  $  début, fin    x*  x+  x?     x plusieurs fois, ou absent       \.  un vrai point
struct pattern {
    const char *text;
    int ignore_case;                                // é et É compris
    int plain;                                      // un simple texte, sans . ni *
};
// Cherche dans `line` à partir de `from`. Si c'est trouvé, renvoie 1, le début et la fin.
int find_pattern(const struct pattern *p, const char *line, const char *from,
                 const char **start, const char **end);
int has_capital(const char *s);                     // « Abc » oui, « abc » non

// test et [ ]
#define CONDITION_HELP "test -f FILE   (or -d -e -s -r -w -x -z -n)   test A = B   (or !=)   " \
                       "test 1 -lt 2   (or -le -gt -ge -eq -ne)"
int condition(int count, char **words);             // 1 vrai, 0 faux, -1 incompréhensible

#endif
