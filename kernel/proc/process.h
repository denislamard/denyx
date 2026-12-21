// kernel/proc/process.h : les processus
//
// Un processus est un programme en cours : un espace d'adressage à lui, un thread
// qui l'exécute, des fichiers ouverts. Il peut se dédoubler (fork), puis remplacer
// son programme par un autre (exec). Quand il se termine, son parent lit son
// résultat (wait) ; en attendant, il en reste une trace, un « zombie ».
//
// L'espace d'adressage d'un programme :
//   0x0000000000000000  vide : un pointeur nul provoque une faute
//   0x0000000000400000  code et données, où le fichier ELF le demande
//                       puis le tas, qui grandit vers le haut (brk)
//   0x00007FFFFFFFF000  la pile, qui descend
#ifndef PROCESS_H
#define PROCESS_H

#include <stddef.h>

#include "arch/x86_64/user_mode.h"
#include "fs/file.h"
#include "mm/pmm.h"
#include "proc/area.h"
#include "proc/identity.h"

#define USER_START  0x10000ull
// La dernière page n'est jamais donnée : après un « syscall » placé tout au bout,
// l'adresse de retour serait impossible et sysret échouerait dans le noyau
#define USER_END    0x00007FFFFFFFF000ull
#define STACK_LIMIT (8ull << 20)
#define STACK_START (USER_END - STACK_LIMIT)
#define HEAP_LIMIT  (1ull << 30)
#define USER_FLAGS  0x202ull            // RFLAGS : interruptions permises

#define MAX_PROCESSES  256
#define ARGUMENTS_SIZE 32768            // tous les arguments d'un programme

struct process {
    uint8_t fpu[FPU_SIZE] __attribute__((aligned(16)));
    uint32_t pid;                       // 0 = le noyau lui-même
    char name[32];
    char command[128];                  // avec ses arguments, coupés s'ils sont trop longs
    struct process *parent;
    struct process *next;               // dans la liste de tous
    struct thread *thread;
    struct address_space memory;
    struct identity identity;
    struct file_table files;
    char directory[PATH_SIZE];          // où commencent les chemins relatifs
    int signal;                         // celui qui l'arrête, 0 = aucun
    uint64_t handlers[SIGNAL_COUNT];    // SIGNAL_DEFAULT, SIGNAL_IGNORE, ou sa fonction
    uint64_t signal_return;             // où elle doit revenir
    uint32_t pending, blocked;          // un bit par signal : arrivé, à garder pour plus tard
    uint32_t blocked_before;            // pendant SYS_SIGNAL_WAIT
    int waiting_signal;
    uint64_t alarm;                     // le battement où l'envoyer, 0 = aucune
    uint32_t group;                     // voir syscall.h
    int console;                        // où il lit et écrit, à partir de 0
    int stopped;                        // signal qui l'a suspendu, 0 = aucun
    int stop_reported;                  // son parent le sait déjà
    int resumed_since;                  // il a repris depuis sa dernière lecture
    struct thread_queue resumed;        // lui, quand il est suspendu
    int orphan;                         // personne n'attend sa fin
    int finished, status;
    struct thread_queue waiting;        // lui, quand il attend un enfant
    struct interrupt_frame start;       // son état au départ
};

// Les textes des arguments, l'un derrière l'autre, puis ceux de l'environnement
struct arguments {
    char *text;                         // ARGUMENTS_SIZE octets
    size_t size;
    int count, environment_count;
};
int arguments_add(struct arguments *a, const char *text);

// exec.c : prépare un espace d'adressage avec ce programme
struct image {
    struct address_space memory;
    uint64_t entry, stack;
    uint32_t set_uid, set_gid;          // s'il est setuid, sinon KEEP_OWNER
};
int image_load(const char *path, const struct arguments *a, struct image *image);

void process_init(void);
struct process *process_current(void);      // 0 dans un thread du noyau
uint32_t process_parent(void);              // le numéro du parent

// Lance un programme depuis le noyau, avec l'écran et le clavier, et attend sa
// fin. Renvoie son résultat (EXIT_CODE, EXIT_SIGNAL) ou une erreur.
int process_run(const char *path, const char *const arguments[]);

// Les appels système du même nom
int process_fork(const struct interrupt_frame *f);
int process_exec(struct interrupt_frame *f, const char *path, const struct arguments *a);
__attribute__((noreturn)) void process_exit(int status);
int process_wait(int pid, int *status, int options);    // WAIT_...
int process_kill(int pid, int signal);                  // -groupe : tout le groupe
int process_set_group(int pid, int group);
int process_get_group(int pid);
int process_set_foreground(int group);                  // 0 : seulement le demander
// Arrête ce que l'utilisateur précédent a laissé sur cette console. Un de ses programmes
// pourrait sinon lire le mot de passe du suivant.
int process_hang_up(void);
int process_use_console(int number);                    // à partir de 1 ; 0 : demander

// Le programme en cours peut-il lire le clavier ? Toujours vrai pour le noyau.
int process_in_foreground(void);
// Suspend le programme jusqu'à ce qu'il le puisse. Renvoie 0, ou une erreur s'il doit
// se terminer.
int process_wait_foreground(void);

// Une exception en ring 3 : arrête le programme, sauf s'il suffisait de lui donner
// une page
void process_fault(struct interrupt_frame *f);
// Avant de revenir en ring 3 : se termine, reste suspendu, ou va dans la fonction choisie
// pour un signal, si l'un d'eux est arrivé
void process_before_user(struct interrupt_frame *f);
// A-t-il été suspendu puis repris depuis le dernier appel ?
int process_was_resumed(void);

int process_list(char *text, int size);     // pour /proc/processes

// Protège la liste, les liens de parenté, les signaux et les fins. Il doit être pris pour
// les deux fonctions suivantes.
extern struct spinlock process_lock;
int process_send_signal(struct process *p, int signal);     // 0 s'il n'a pas d'effet
void process_each(void (*work)(struct process *p, void *argument), void *argument);

// ── signal.c : les appels système des signaux ──
int signal_set(int signal, uint64_t handler, uint64_t back);
int64_t signal_block(uint32_t blocked, int change);     // renvoie ce qui l'était avant
int signal_wait(uint32_t blocked);
int64_t signal_alarm(uint64_t ms);
__attribute__((noreturn)) void signal_return(struct interrupt_frame *f);
// Après une faute : 1 si le programme a une fonction pour elle
int signal_handle_fault(struct interrupt_frame *f, int signal);
void signal_tick(void);                     // à chaque battement : les alarmes

// ── memory.c : la mémoire du programme en cours ──
// Une adresse donnée par un programme peut être n'importe quoi. On ne la suit
// jamais directement : on cherche sa page dans les tables, on vérifie ses droits,
// et on la touche par la correspondance directe du noyau.
int user_check(uint64_t address, uint64_t size, int writing);
int user_read(void *to, uint64_t address, uint64_t size);
int user_write(uint64_t address, const void *from, uint64_t size);
// Un texte et son 0 final. Renvoie sa longueur, ou une erreur.
int64_t user_read_text(char *to, uint64_t address, uint64_t size);

// Écrit dans un espace d'adressage qui n'est pas forcément en service
int space_write(uint64_t space, uint64_t address, const void *from, uint64_t size);

#endif
