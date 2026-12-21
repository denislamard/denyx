// unistd.h : les appels système d'Unix
//
// En cas d'échec, ces fonctions renvoient -1 et mettent la raison dans errno.
#ifndef _UNISTD_H
#define _UNISTD_H

#include <sys/types.h>

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define SEEK_SET 0              // depuis le début
#define SEEK_CUR 1              // depuis la position actuelle
#define SEEK_END 2              // depuis la fin

// Pour access : les mêmes nombres que dans les droits
#define F_OK 0                  // existe-t-il ?
#define X_OK 1
#define W_OK 2
#define R_OK 4

// ── Les fichiers ──
ssize_t read(int fd, void *buffer, size_t count);           // 0 = fin du fichier
ssize_t write(int fd, const void *buffer, size_t count);
int close(int fd);
off_t lseek(int fd, off_t offset, int from);                // SEEK_...
int dup(int fd);                                            // le plus petit numéro libre
int dup2(int from, int to);
int pipe(int fds[2]);                                       // [0] pour lire, [1] pour écrire
int isatty(int fd);                                         // 1 si c'est la console
int access(const char *path, int rights);                   // 0 si on a ces R_OK...
int chdir(const char *path);
char *getcwd(char *path, size_t size);
int rmdir(const char *path);
int unlink(const char *path);
int link(const char *path, const char *new_name);           // un deuxième nom
int chown(const char *path, uid_t uid, gid_t gid);          // (uid_t)-1 : ne pas changer
void sync(void);
int truncate(const char *path, off_t length);               // seulement à 0, pour l'instant

// ── Les processus ──
pid_t fork(void);                               // 0 chez l'enfant, son numéro chez le parent
// Remplace le programme. Ne revient qu'en cas d'échec. Celles avec « p » cherchent dans
// $PATH, celles avec « l » prennent les arguments un par un, terminés par 0.
int execve(const char *path, char *const argv[], char *const envp[]);
int execv(const char *path, char *const argv[]);            // avec environ
int execvp(const char *name, char *const argv[]);
int execl(const char *path, const char *arg, ...);
int execlp(const char *name, const char *arg, ...);
__attribute__((noreturn)) void _exit(int code);             // sans vider les FILE
pid_t getpid(void);
pid_t getppid(void);
// Les groupes de processus. Une commande comme « ls | wc » en forme un : seul le groupe
// au premier plan de la console reçoit Ctrl+C et peut lire le clavier.
int setpgid(pid_t pid, pid_t group);            // pid 0 : moi ; group 0 : mon numéro
pid_t getpgid(pid_t pid);                       // pid 0 : moi
pid_t getpgrp(void);
pid_t tcgetpgrp(int fd);                        // le groupe au premier plan
int tcsetpgrp(int fd, pid_t group);

// ── Les utilisateurs ──
// Les « effectifs » sont ceux qui comptent : ils ne diffèrent des autres que dans un
// programme setuid
uid_t getuid(void);
gid_t getgid(void);
uid_t geteuid(void);
gid_t getegid(void);
int setuid(uid_t uid);                          // seul root peut prendre n'importe lequel
int setgid(gid_t gid);
int getgroups(int size, gid_t list[]);          // les groupes en plus ; renvoie combien

// ── Le temps ──
unsigned sleep(unsigned seconds);               // 0, ou ce qui restait s'il est interrompu
int usleep(useconds_t microseconds);
unsigned alarm(unsigned seconds);               // SIGALRM dans tant de secondes ; 0 : annule
int pause(void);                                // attend un signal

// ── La mémoire ──
void *sbrk(long change);                        // déplace la fin du tas, rend l'ancienne

// ── Les options : « ls -l -a dossier », « head -n 5 » ──
// Renvoie l'option suivante, -1 après la dernière, ou '?' si elle est inconnue (et
// l'affiche, sauf si opterr vaut 0). Un « : » dans `known` dit que la lettre d'avant a
// une valeur, mise dans optarg. optind est ensuite le premier mot qui n'est pas une option.
int getopt(int argc, char *const argv[], const char *known);
extern char *optarg;
extern int optind, opterr, optopt;

extern char **environ;                          // « NOM=valeur », terminé par 0

#endif
