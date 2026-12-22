// stdlib.h : la mémoire, les nombres, les tris et la fin du programme
#ifndef _STDLIB_H
#define _STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 2147483647

// ── La mémoire ──
void *malloc(size_t size);                      // 0 = plus de mémoire
void *calloc(size_t count, size_t size);        // remplie de zéros
void *realloc(void *p, size_t size);            // agrandit, en déplaçant s'il le faut
void free(void *p);

// ── La fin ──
__attribute__((noreturn)) void exit(int code);  // vide les FILE, puis s'arrête
__attribute__((noreturn)) void abort(void);     // s'arrête avec SIGABRT
int atexit(void (*f)(void));                    // à appeler par exit, dans l'ordre inverse
int system(const char *command);                // la lance avec /bin/sh -c ; rend sa fin

// ── Les nombres ──
// strtol : « 42 », « -7 », « 0x1F » (base 16), « 017 » (base 8). *end reçoit la suite du
// texte. Trop grand : la plus grande valeur, et errno = ERANGE.
long strtol(const char *text, char **end, int base);
long long strtoll(const char *text, char **end, int base);
unsigned long strtoul(const char *text, char **end, int base);
unsigned long long strtoull(const char *text, char **end, int base);
int atoi(const char *text);                     // 0 si ce n'est pas un nombre
long atol(const char *text);
long long atoll(const char *text);
double strtod(const char *text, char **end);    // « 3.14 », « -2e10 », « inf », « nan »
float strtof(const char *text, char **end);
long double strtold(const char *text, char **end);
double atof(const char *text);
int abs(int v);
long labs(long v);
long long llabs(long long v);
// Le quotient et le reste ensemble : div(7, 2) donne { 3, 1 }
typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;
div_t div(int numerator, int denominator);
ldiv_t ldiv(long numerator, long denominator);
lldiv_t lldiv(long long numerator, long long denominator);
int rand(void);                                 // de 0 à RAND_MAX
void srand(unsigned seed);

// ── Les caractères de plusieurs octets ──
// denyx n'a que la locale « C » : un caractère y est un octet. MB_CUR_MAX vaut donc 1.
#define MB_CUR_MAX ((size_t)1)
int mblen(const char *s, size_t n);
int mbtowc(wchar_t *to, const char *s, size_t n);
int wctomb(char *to, wchar_t c);
size_t mbstowcs(wchar_t *to, const char *from, size_t n);
size_t wcstombs(char *to, const wchar_t *from, size_t n);

// ── Les fichiers temporaires ──
// mkstemp : crée et ouvre un fichier neuf. Les six X de la fin du modèle sont remplacés :
// « /tmp/noteXXXXXX » devient « /tmp/note4f9a1c ». mkdtemp : pareil pour un dossier.
int mkstemp(char *pattern);
char *mkdtemp(char *pattern);

// ── Les tris ──
// compare renvoie < 0, 0 ou > 0. qsort ne garde pas forcément l'ordre de deux égaux.
void qsort(void *list, size_t count, size_t size, int (*compare)(const void *, const void *));
void *bsearch(const void *key, const void *list, size_t count, size_t size,
              int (*compare)(const void *, const void *));

// ── L'environnement : des textes « NOM=valeur » transmis aux programmes lancés ──
char *getenv(const char *name);                 // 0 s'il manque
int setenv(const char *name, const char *value, int replace);  // replace 0 : garder l'ancien
int unsetenv(const char *name);

// ── Les chemins ──
// Le chemin complet d'un fichier qui existe, depuis « / », sans « . », « .. » ni « // ».
// resolved : au moins PATH_MAX octets, ou 0 pour le recevoir de malloc (free ensuite).
char *realpath(const char *path, char *resolved);

#endif
