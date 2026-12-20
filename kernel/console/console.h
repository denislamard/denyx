// kernel/console/console.h : du texte à l'écran
#ifndef CONSOLE_H
#define CONSOLE_H

#include "bootinfo.h"

enum color { WHITE, GRAY, GREEN, YELLOW, RED, BLUE };

// Efface l'écran. Sans écran (PIXEL_NONE), la console ne fait rien.
void console_init(const struct boot_info *bi);
// La nouvelle adresse de l'écran, quand les tables de pages changent
void console_set_screen(void *address);
void console_set_color(enum color c);

// Affiche un octet d'un texte en UTF-8. \n va au début de la ligne suivante, \r
// au début de la ligne, et \b recule d'un caractère sans l'effacer.
void console_putc(char c);

// Taille en caractères, et grossissement de la police
void console_size(uint32_t *columns, uint32_t *rows, uint32_t *scale);

#endif
