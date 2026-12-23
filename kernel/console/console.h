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
// au début de la ligne, et \b recule d'un caractère sans l'effacer. \t va à la
// prochaine colonne multiple de 8, sans rien effacer non plus.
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
//
// Les programmes d'autres machines, vus à travers ssh (vim, less, top, nano...),
// en demandent davantage. Ils prennent la console pour un « xterm », le terminal le
// plus répandu, dont voici ce qu'elle comprend en plus :
//   ESC[h;br         seules les lignes h à b défilent (la ligne d'état de vim reste en
//                    bas) ; ESC[r : de nouveau tout l'écran
//   ESC[nL  ESC[nM   insère, supprime n lignes ici ; le bas de cette zone suit
//   ESC[nS  ESC[nT   fait défiler la zone de n lignes vers le haut, vers le bas
//   ESC D   ESC M  ESC E     une ligne plus bas, plus haut (la zone défile au bord), ou
//                            au début de la ligne suivante
//   ESC[n@  ESC[nP  ESC[nX   insère, supprime, efface n cases dans la ligne
//   ESC[4h  ESC[4l   écrire pousse la fin de la ligne, ou la remplace
//   ESC[?7l ESC[?7h  au bord droit, rester sur la dernière colonne, ou passer à la ligne
//   ESC[nE  ESC[nF   n lignes plus bas, plus haut, en début de ligne
//   ESC[nI  ESC[nZ   n tabulations en avant, en arrière
//   ESC[nb           répète n fois le dernier caractère
//   ESC 7   ESC 8    retient la place du curseur, ses couleurs et son style ; y revient
//   ESC ( 0  ESC ( B les lettres de « ` » à « ~ » deviennent des morceaux de cadre
//                    (lqqk donne ┌──┐), ou redeviennent des lettres
//   ESC[38;5;nm  ESC[38;2;r;v;bm  (48 pour le fond)  une couleur parmi 256, ou
//                    quelconque : la plus proche des 16 que nous avons
//   ESC[!p           défait tous ces réglages, sans toucher à ce qui est affiché ;
//                    ESC c efface aussi l'écran
//   ESC ] ... suivi de la sonnerie (\a) ou de ESC \    un titre de fenêtre : lu, pas affiché
// Les autres séquences d'un xterm (la souris, le clignotement, les questions posées au
// terminal...) sont lues jusqu'au bout et laissées sans effet.
void console_putc(int console, char c);
void console_draw(void);

int console_active(void);                   // celle qui est affichée
void console_show(int console);             // en affiche une autre

// Taille en caractères, et grossissement de la police
void console_size(uint32_t *columns, uint32_t *rows, uint32_t *scale);
// Taille d'une case en pixels ; 0 sans écran
void console_cell_size(uint32_t *width, uint32_t *height);

// ── Les images ──
// Une image occupe un rectangle de cases, comme du texte : elle défile avec lui, elle
// revient quand on repasse sur sa console, et un caractère écrit dessus en remplace une
// case. La console garde ses pixels tant qu'une case au moins la montre.

// Pose une image, son coin en haut à gauche sur la case du curseur, qui ne bouge pas.
// Elle ne fait pas défiler l'écran : ce qui dépasserait n'est pas montré. `pixels`
// vient de kmalloc et appartient ensuite à la console : width × height pixels de 4
// octets, dans l'ordre rouge, vert, bleu, puis un octet libre. Une image ne peut pas
// être plus grande que l'écran. Renvoie 0, ou une erreur : les pixels restent alors à
// celui qui appelle. Appeler d'abord console_retire_image ; ERROR_BUSY veut dire que la
// place a été prise entre-temps, et qu'il faut recommencer.
int console_put_image(int console, uint32_t *pixels, uint32_t width, uint32_t height);
// Fait de la place pour une image de `pixels` pixels. Renvoie les pixels d'une image à
// rendre avec kfree, une fois le verrou relâché : une image qui n'est plus sur aucune
// console, ou sinon la plus ancienne, dont les cases sont alors effacées. Renvoie 0
// quand il y a la place : à appeler jusque-là.
uint32_t *console_retire_image(uint64_t pixels);

// ── La capture d'écran ──
// La taille de l'écran en pixels ; 0 sans écran
void console_screen_size(uint32_t *width, uint32_t *height);
// Dessine dans `pixels` ce que cette console montre, ou montrerait si elle était celle
// qui est affichée : le texte, les images et le curseur, au pixel près. Rien n'est relu
// de l'écran, ce qui serait lent : tout est redessiné à partir des cases. `pixels` a la
// taille de l'écran, 4 octets par pixel dans l'ordre rouge, vert, bleu, puis un octet
// libre, ligne après ligne en partant du haut. Renvoie 0, ou ERROR_NO_DEVICE s'il n'y a
// pas d'écran ou si cette console n'a jamais reçu de mémoire.
int console_capture(int console, uint32_t *pixels);

#endif
