// denyx/system.h : ce que denyx offre en plus d'Unix
//
// Comme les fonctions standard, celles-ci renvoient -1 en cas d'échec et mettent la
// raison dans errno.
#ifndef _DENYX_SYSTEM_H
#define _DENYX_SYSTEM_H

#include <stddef.h>
#include <sys/types.h>
#include <denyx/syscall.h>          // les numéros des appels, KEY_..., POWER_...

// L'appel système lui-même : le résultat du noyau tel quel, négatif en cas d'erreur
// (ERROR_... de denyx/error_codes.h), sans toucher à errno
long syscall(long number, long a, long b, long c);
long syscall6(long number, long a, long b, long c, long d, long e, long f);

// ── Le clavier et les consoles ──
int read_key(void);                             // un caractère Unicode, ou KEY_UP...
int read_key_ms(long ms);                       // -1 et ETIMEDOUT si rien ne vient
int ctrl_c_pressed(void);                       // 1 si Ctrl+C a été tapé entre-temps
int console_size(int fd, int *columns, int *rows);  // -1 si ce n'est pas la console
int use_console(int number);                    // de 1 à 6 ; 0 : demander laquelle
int show_console(int number);                   // comme Alt+F1 à Alt+F6
int hang_up(void);                              // y arrêter ceux qui ne sont pas à root

// ── Le temps, en millisecondes ──
int sleep_ms(long ms);
long alarm_ms(long ms);                         // SIGALRM dans ms ; 0 : annule
long clock_us(void);                            // microsecondes depuis le démarrage

// ── Les fichiers ──
ssize_t write_all(int fd, const void *buffer, size_t count);   // recommence s'il le faut
int same_file(const char *a, const char *b);    // 1 si c'est le même (deux noms...)
int disk_info(const char *path, struct disk_info *info);    // le disque où il se trouve

// ── Le système ──
int power(long action);                         // POWER_OFF ou POWER_REBOOT
int kernel(const char *command);                // une commande de la console du noyau
int ask_init(const char *action, const char *name);     // à init : « start », « stop »...

#endif
