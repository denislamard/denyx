// denyx/screen.h : les programmes qui occupent tout l'écran (less, edit, top)
//
// On compose chaque ligne, puis screen_show n'envoie que celles qui ont changé :
//   screen_row(0);  screen_style(STYLE_BAR);  screen_print("titre");  screen_fill();
//   screen_show(-1, 0);
// Les séquences envoyées sont décrites dans kernel/console/console.h.
#ifndef _DENYX_SCREEN_H
#define _DENYX_SCREEN_H

#include <stddef.h>
#include <stdint.h>
#include <denyx/syscall.h>              // KEY_UP...

#define STYLE_NORMAL "\033[0m"
#define STYLE_BAR    "\033[7m"          // texte noir sur fond clair
#define STYLE_GRAY   "\033[90m"
#define STYLE_GREEN  "\033[32m"
#define STYLE_YELLOW "\033[33m"
#define STYLE_RED    "\033[31m"
#define KEY_ESCAPE   27

extern int screen_columns, screen_rows;
int screen_open(void);                              // -1 si ce n'est pas la console
void screen_close(void);                            // rend l'écran tel qu'il était
void screen_row(int row);                           // commence cette ligne, de 0 à rows - 1
void screen_skip(int cells);                        // ce qui dépasse à gauche
void screen_style(const char *style);
void screen_text(const char *s, size_t length);     // ^A pour Ctrl+A, des espaces pour Tab
__attribute__((format(printf, 1, 2))) void screen_print(const char *format, ...);
void screen_fill(void);                             // des espaces jusqu'au bord
void screen_show(int row, int column);              // et place le curseur ; row -1 : caché
int screen_key(long ms);                            // une touche ; ms 0 : sans limite
// Une question sur la dernière ligne. 0 si on y a renoncé (Échap).
int screen_ask(const char *question, char *answer, size_t size);
int character_cells(uint32_t c, int column);        // la place qu'il prend à l'écran

#endif
