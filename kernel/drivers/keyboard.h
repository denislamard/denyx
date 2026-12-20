// kernel/drivers/keyboard.h : les touches, d'où qu'elles viennent
//
// Chaque pilote de clavier (PS/2, USB) donne ici les codes des touches. Ceux
// qui veulent lire le clavier n'ont pas à savoir comment il est branché.
// Les codes sont ceux du PS/2, « jeu n° 1 », que keymap.c sait traduire.
#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdint.h>

// Pour les pilotes : ajoute des codes. Utilisable dans une interruption.
void keyboard_add_codes(const uint8_t *codes, int count);

// Le prochain code. Dort tant qu'il n'y en a pas.
uint8_t keyboard_read_code(void);

#endif
