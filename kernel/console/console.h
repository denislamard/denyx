// kernel/console/console.h : du texte à l'écran, sur plusieurs consoles
//
// Chaque console a son contenu, sa couleur et son curseur. Une seule est affichée :
// les autres avancent en mémoire, et apparaissent à jour quand on y passe. La n° 0,
// « console 1 » pour l'utilisateur, est aussi celle du noyau.
//
// Écrire ne change que la mémoire. console_draw envoie ensuite les différences à
// l'écran. kprintf fait les deux, avec le verrou que ces fonctions demandent.
#ifndef CONSOLE_H
#define CONSOLE_H

#include "bootinfo.h"

#define CONSOLE_COUNT 6

// Dans l'ordre des séquences ANSI : ESC[31m est le rouge
enum color { BLACK, RED, GREEN, YELLOW, BLUE, MAGENTA, CYAN, WHITE, GRAY };

// Efface l'écran. Sans écran (PIXEL_NONE), la console ne fait rien.
void console_init(const struct boot_info *bi);
// Prépare les autres consoles, dès que kmalloc fonctionne
void console_init_others(void);
// La nouvelle adresse de l'écran, quand les tables de pages changent
void console_set_screen(void *address);

// La console où doit écrire le code en cours : celle du programme, ou la n° 0. Pendant
// un plantage, celle qui est affichée. process.c fournit la fonction.
extern int (*console_of_caller)(void);
int console_current(void);
void console_set_color(enum color c);       // pour cette console

// Affiche un octet d'un texte en UTF-8. \n va au début de la ligne suivante, \r
// au début de la ligne, et \b recule d'un caractère sans l'effacer.
// Les programmes qui gèrent l'écran envoient des « séquences ANSI », celles de tous
// les terminaux. ESC vaut \033, et n vaut 1 s'il manque :
//   ESC[nA  ESC[nB   monte, descend          ESC[nC  ESC[nD   à droite, à gauche
//   ESC[l;cH         va ligne l, colonne c   ESC[nG  ESC[nd   colonne n, ligne n
//   ESC[K   ESC[1K  ESC[2K   efface la fin de la ligne, le début, la ligne
//   ESC[J   ESC[1J  ESC[2J   efface la fin de l'écran, le début, tout
//   ESC[s   ESC[u    retient la place du curseur, y revient
//   ESC[0m  ESC[1m   normal, gras            ESC[4m  ESC[7m   souligné, en négatif
//   ESC[31m ESC[41m  texte rouge, fond rouge (30 à 37, 40 à 47 : enum color)
//   ESC[91m ESC[101m la même chose, plus clair
//   ESC[1;33;44m     plusieurs à la fois
//   ESC[?25h  ESC[?25l       montre, cache le curseur
//   ESC[?1049h  ESC[?1049l   un second écran, vide, pour less ou edit ; puis le
//                            premier revient tel qu'il était
void console_putc(int console, char c);
void console_draw(void);

int console_active(void);                   // celle qui est affichée
void console_show(int console);             // en affiche une autre

// Taille en caractères, et grossissement de la police
void console_size(uint32_t *columns, uint32_t *rows, uint32_t *scale);

#endif
