// kernel/lib/kprintf.h : le printf du noyau (écran + port série)
//
// Le texte va à la console du programme en cours, ou à la première pour le noyau
// lui-même. Le port série reçoit la première console et celle qui est affichée.
#ifndef KPRINTF_H
#define KPRINTF_H

#include <stddef.h>
#include <stdint.h>

// Formats : %s %c %d %u %x %p %%, avec l pour 64 bits (%ld %lu %lx), une
// largeur (%8u), des zéros devant (%016lx) ou un alignement à gauche (%-10s).
// L'attribut demande à gcc de vérifier les arguments, comme pour printf.
__attribute__((format(printf, 1, 2))) void kprintf(const char *format, ...);

// Même chose dans un texte de `size` octets, coupé s'il est trop long. Renvoie
// sa longueur, sans le 0 final.
__attribute__((format(printf, 3, 4)))
int format_text(char *text, int size, const char *format, ...);

// Affiche des octets tels quels, zéros compris, sur la console de ce numéro. Avec
// draw à 0, ils n'apparaîtront à l'écran qu'à l'appel suivant.
void kprint_bytes(int console, const char *bytes, size_t count, int draw);

// Affiche une autre console. Utilisable dans une interruption.
void kprint_show_console(int console);

// Pose une image à la place du curseur de cette console : voir console_put_image.
// Si elle est acceptée (0), ses pixels, venus de kmalloc, ne sont plus à nous.
int kprint_image(int console, uint32_t *pixels, uint32_t width, uint32_t height);

// Copie dans `pixels` ce que montre cette console : voir console_capture
int kprint_capture(int console, uint32_t *pixels);

// Erreur dont on ne peut pas se remettre : message en rouge, puis arrêt
__attribute__((noreturn, format(printf, 1, 2))) void panic(const char *format, ...);

// Le début commun d'un plantage : arrête les autres processeurs, et permet
// d'afficher même si l'un d'eux tenait le verrou de l'affichage. Si un
// plantage est déjà en cours, arrête aussi celui-ci.
void panic_begin(void);
int panic_in_progress(void);

#endif
