// kernel/drivers/keymap.h : des touches aux caractères
#ifndef KEYMAP_H
#define KEYMAP_H

#include <stdint.h>

#define KEYMAP_NAME "French AZERTY"

// Interprète un code du clavier. Range dans `out` les caractères Unicode
// obtenus et renvoie leur nombre, de 0 à 2 : une touche relâchée n'en donne
// aucun, un accent suivi d'une consonne en donne deux (^ puis t).
// Entrée donne \n, Retour arrière \b, Ctrl+C donne 3.
int keymap_decode(uint8_t code, uint32_t out[2]);

#endif
