// sh : le shell, découpé en plusieurs fichiers
//
//   main.c        la boucle : lire une commande, la comprendre, l'exécuter
//   edit.c        taper une ligne : flèches, historique, Tab
//   parse.c       du texte à un arbre : « a | b && c » devient des nœuds reliés
//   expand.c      $NOM, *, ? et les guillemets, juste avant de lancer
//   variables.c   les variables, les alias et les paramètres $1, $2...
//   run.c         parcourir l'arbre, lancer les programmes
//   jobs.c        les commandes suspendues ou en arrière-plan
//   trap.c        des commandes pour quand un signal arrive
//   builtins.c    les commandes du shell lui-même
#ifndef SH_H
#define SH_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

// ── main.c ──
// Avec un clavier : invite, historique, et chaque commande dans son groupe. Faux
// dans un script, et dans les copies du shell créées pour un tube ou un « & ».
extern int shell_pid;                   // $$, le même dans ses enfants
extern int interactive;
extern int last_code;                   // $? : 0 = réussi
extern int interrupted;                 // Ctrl+C : tout abandonner jusqu'à l'invite

void *allocate(size_t size);            // rempli de 0 ; sans mémoire, sh se termine
char *copy_text(const char *s, size_t length);

// Un texte qui s'allonge, toujours terminé par 0
struct text {
    char *s;
    size_t length, room;
};
void text_add(struct text *t, const char *s, size_t n);
void text_put(struct text *t, char c);

// Une liste de textes, terminée par 0 comme argv
struct list {
    char **items;
    int count, room;
};
void list_add(struct list *l, char *item);      // prend l'élément, sans le copier
void list_sort(struct list *l);
void list_free(struct list *l);                 // et ses éléments

int run_text(const char *text);                 // sh -c
int run_file(const char *path);                 // source, ou sh fichier
void close_scripts(void);                       // chez un enfant

// ── parse.c ──
enum node_kind {
    SIMPLE,                             // words, assignments
    PIPELINE,                           // a, puis ses voisins par next
    AND, OR, SEQUENCE,                  // a puis b
    NOT, BACKGROUND,                    // a
    IF,                                 // if a ; then b ; else c
    WHILE, UNTIL,                       // while a ; do b
    FOR,                                // for name in words ; do b
};

struct word {
    struct word *next;
    char *text;                         // tel que tapé, guillemets compris
};

struct redirect {
    struct redirect *next;
    int fd;                             // celui qu'on remplace
    enum { FROM_FILE, TO_FILE, APPEND_FILE, TO_FD } kind;
    char *target;
};

struct node {
    enum node_kind kind;
    struct node *a, *b, *c, *next;
    struct word *words, *assignments;
    struct redirect *redirects;
    char *name;
    char *source;                       // ce qui a été tapé, pour jobs
};

// INCOMPLETE : il manque la suite (un guillemet, un « fi »...). EMPTY : rien à faire.
enum parse_result { PARSED, EMPTY, INCOMPLETE, WRONG };
enum parse_result parse(const char *text, struct node **tree);
void free_tree(void);                   // oublie les arbres créés depuis le début
void *save_tree(void);                  // ... ou depuis save_tree : « source » lit des
void restore_tree(void *mark);          // commandes pendant qu'on en exécute une
int is_name(const char *s, size_t length);      // un nom de variable possible
int is_keyword(const char *s);

// ── expand.c ──
void expand_words(const struct word *w, struct list *out);
char *expand_one(const char *text);     // en un seul texte, sans * ni ?

// ── variables.c ──
void variables_init(void);
const char *get_variable(const char *name);     // 0 si elle n'existe pas
void set_variable(const char *name, const char *value, int export);
void unset_variable(const char *name);
void export_variable(const char *name);
void show_variables(int exported_only);

extern char **parameters;               // $0, $1...
extern int parameter_count;             // $# : sans compter $0

const char *get_alias(const char *name);
void set_alias(const char *name, const char *value);    // value 0 : l'enlève
void show_aliases(void);
void list_aliases(struct list *out, const char *start);

// ── run.c ──
int run(const struct node *n);          // renvoie aussi last_code
extern int loops;                       // combien de boucles autour de nous
extern int to_leave;                    // break et continue : combien en quitter
extern int to_continue;                 // ... et reprendre la dernière
int find_program(const char *name, char path[PATH_MAX]);
void forget_saved_files(void);          // chez un enfant

// ── jobs.c ──
struct job {
    struct job *next;
    int number;                         // 1, 2... ; 0 = attendu tout de suite
    int group;
    int count, *pids;                   // pids à 0 : terminé
    int left, stopped;                  // programmes vivants, et parmi eux suspendus
    int stopping_signal;
    int status;                         // celui du dernier programme du tube
    int last_pid;
    int changed;                        // à annoncer avant la prochaine invite
    char *source;
};

struct job *job_create(int count, const char *source);
void job_add(struct job *j, int pid);
void job_background(struct job *j);     // lui donne un numéro
int job_wait(struct job *j);            // au premier plan. Renvoie son code.
int job_continue(struct job *j, int in_foreground);
struct job *job_find(const char *name); // « %1 », un pid, ou 0 = le dernier
void jobs_update(int blocking);         // lit les fins et les suspensions
void jobs_announce(void);
void jobs_show(void);
int jobs_stopped(void);                 // combien sont suspendues
int jobs_wait_all(void);
void jobs_forget(void);                 // chez un enfant : ce ne sont pas les siennes
extern int last_background;             // $!
int status_code(int status);

// ── builtins.c ──
typedef int builtin(char **words);
builtin *find_builtin(const char *name);
void list_builtins(struct list *out, const char *start);

// ── trap.c ──
int do_trap(char **words);
int traps_run(void);                    // pour les signaux arrivés. 128 + le dernier, ou 0
void traps_run_exit(void);
void traps_forget(void);                // chez un enfant

// ── edit.c ──
// Renvoie le texte tapé (à libérer), ou 0 pour Ctrl+D. Ctrl+C donne interrupted.
char *edit_line(const char *prompt);
void history_load(void);
void history_add(const char *line);
int history_show(void);
void history_clear(void);

#endif
