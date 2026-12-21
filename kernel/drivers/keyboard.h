// kernel/drivers/keyboard.h : les touches, d'où qu'elles viennent
//
// Chaque pilote de clavier (PS/2, USB) donne ici les codes des touches. Ceux
// qui veulent lire le clavier n'ont pas à savoir comment il est branché.
// Les codes sont ceux du PS/2, « jeu n° 1 », que keymap.c traduit aussitôt.
#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdint.h>

#define CTRL_C 3
#define CTRL_D 4
#define CTRL_Z 26

// Pour les pilotes : ajoute des codes. Utilisable dans une interruption.
void keyboard_add_codes(const uint8_t *codes, int count);

// Les touches vont à la console affichée, et chaque programme lit celles de la sienne.
// Alt+F2 ne montre une console que si elle sert : elle est déclarée ici.
void keyboard_use_console(int console);

// Le prochain caractère Unicode, ou KEY_... (syscall.h). Dort tant qu'il n'y en a
// pas. Renvoie ERROR_INTERRUPTED si le programme qui attend doit s'arrêter, et
// KEYBOARD_NOT_OURS s'il n'a plus le droit de lire : voir process_wait_foreground.
// `ms` limite l'attente : ERROR_TIMED_OUT si rien n'est venu. 0 = pas de limite.
#define KEYBOARD_NOT_OURS (-1000)
int64_t keyboard_read(uint32_t ms);
int keyboard_has_character(void);   // la prochaine lecture sera immédiate

// Si Ctrl+C a été tapé, l'oublie avec ce qui le précède et renvoie 1
int keyboard_take_ctrl_c(void);
// Le programme au premier plan a changé : réveille ceux qui attendent une touche
void keyboard_wake_readers(void);

// Ctrl+C et Ctrl+Z doivent agir même si personne ne lit le clavier : cette fonction
// est donc appelée dès qu'ils sont tapés, avec la console et le signal. Elle renvoie
// combien de programmes le reçoivent. À 0, c'est un caractère comme les autres.
extern int (*keyboard_on_signal)(int console, int signal);

#endif
