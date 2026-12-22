// stdio.h : lire et écrire avec un tampon, et afficher avec printf
//
// Un FILE garde un fichier ouvert et un tampon. Écrire un octet à la fois ne coûte
// alors presque rien : le noyau ne reçoit le tampon que quand il est plein (ou à
// chaque fin de ligne vers la console, ou sans attendre pour stderr).
//
// Dans denyx, stdout est aussi vidé avant que le programme ne se mette à attendre :
// lire, attendre un enfant, dormir, fork et exec. Une question sans retour à la ligne
// (« Password: ») apparaît ainsi avant la réponse.
#ifndef _STDIO_H
#define _STDIO_H

#include <stdarg.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct stream FILE;
extern FILE *stdin, *stdout, *stderr;

#define EOF (-1)                // la fin, ou une erreur
#define BUFSIZ 4096
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _IOFBF 0                // vidé quand le tampon est plein
#define _IOLBF 1                // ... et à chaque \n (stdout vers la console)
#define _IONBF 2                // sans tampon (stderr)

// mode : "r" lire, "w" vider ou créer puis écrire, "a" écrire à la fin, et "+" pour
// les deux (« r+ »...). « b » est accepté et ne change rien.
FILE *fopen(const char *path, const char *mode);
FILE *fdopen(int fd, const char *mode);
// Fait lire ou écrire un FILE déjà ouvert dans un autre fichier : freopen("log", "w", stdout)
FILE *freopen(const char *path, const char *mode, FILE *f);
int fclose(FILE *f);
int fflush(FILE *f);            // 0 : tous
int fileno(FILE *f);
int setvbuf(FILE *f, char *buffer, int mode, size_t size);
void setbuf(FILE *f, char *buffer);

size_t fread(void *data, size_t size, size_t count, FILE *f);
size_t fwrite(const void *data, size_t size, size_t count, FILE *f);
int fgetc(FILE *f);             // un octet, ou EOF
int getc(FILE *f);
int getchar(void);
int ungetc(int c, FILE *f);     // le remet, pour le prochain fgetc
char *fgets(char *line, int size, FILE *f);     // garde le \n
// Une ligne entière, quelle que soit sa longueur, \n compris : *line est agrandi avec
// malloc. Renvoie sa longueur, ou -1 à la fin.
ssize_t getline(char **line, size_t *size, FILE *f);
ssize_t getdelim(char **line, size_t *size, int end, FILE *f);
int fputc(int c, FILE *f);
int putc(int c, FILE *f);
int putchar(int c);
int fputs(const char *s, FILE *f);
int puts(const char *s);        // et un \n

int fseek(FILE *f, long offset, int from);
long ftell(FILE *f);
int fseeko(FILE *f, off_t offset, int from);     // les mêmes, avec off_t
off_t ftello(FILE *f);
typedef struct { off_t position; } fpos_t;
int fgetpos(FILE *f, fpos_t *position);         // retenir une position, y revenir
int fsetpos(FILE *f, const fpos_t *position);
void rewind(FILE *f);
int feof(FILE *f);              // la fin est-elle atteinte ?
int ferror(FILE *f);            // une erreur est-elle arrivée ?
void clearerr(FILE *f);

// Formats : %d %i %u %x %X %o %c %s %p %f %e %g %a %%, avec - + espace # 0, une largeur,
// une précision (.3), * pour les prendre dans les arguments, hh h l ll z j t pour la
// taille de l'entier, et L pour un long double. Renvoient le nombre de caractères.
__attribute__((format(printf, 1, 2))) int printf(const char *format, ...);
__attribute__((format(printf, 2, 3))) int fprintf(FILE *f, const char *format, ...);
__attribute__((format(printf, 2, 3))) int dprintf(int fd, const char *format, ...);
__attribute__((format(printf, 2, 3))) int sprintf(char *text, const char *format, ...);
__attribute__((format(printf, 3, 4))) int snprintf(char *text, size_t size, const char *format, ...);
__attribute__((format(printf, 2, 3))) int asprintf(char **text, const char *format, ...);
int vprintf(const char *format, va_list args);
int vfprintf(FILE *f, const char *format, va_list args);
int vdprintf(int fd, const char *format, va_list args);
int vsprintf(char *text, const char *format, va_list args);
int vsnprintf(char *text, size_t size, const char *format, va_list args);
int vasprintf(char **text, const char *format, va_list args);   // malloc ; free ensuite

// Lire selon un format : %d %i %u %x %o %f %e %g %a %c %s %[abc] %[^abc] %n %%, avec une
// largeur et * pour ignorer. Renvoient combien de valeurs ont été lues, ou EOF.
// Depuis un FILE, un seul caractère de trop après un nombre revient dans le FILE.
int sscanf(const char *text, const char *format, ...);
int vsscanf(const char *text, const char *format, va_list args);
int fscanf(FILE *f, const char *format, ...);
int vfscanf(FILE *f, const char *format, va_list args);
int scanf(const char *format, ...);
int vscanf(const char *format, va_list args);

// ── Les commandes ──
// popen lance « /bin/sh -c command » ; "r" : lire ce qu'elle écrit, "w" : lui écrire.
// pclose attend sa fin et rend son état, comme waitpid.
FILE *popen(const char *command, const char *mode);
int pclose(FILE *f);

// ── Les fichiers temporaires ──
// tmpfile : un fichier neuf de /tmp, déjà effacé : il disparaît à sa fermeture.
// tmpnam : un nom libre de /tmp (mkstemp, dans stdlib.h, est plus sûr : il crée le
// fichier aussitôt). to = 0 : le nom est écrasé au prochain appel.
#define P_tmpdir "/tmp"
#define L_tmpnam 20
#define TMP_MAX  10000
FILE *tmpfile(void);
char *tmpnam(char *to);

void perror(const char *subject);               // « subject: raison », sur stderr
int remove(const char *path);                   // un fichier ou un dossier vide
int rename(const char *from, const char *to);   // sur le même disque

#endif
