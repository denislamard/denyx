// kernel/lib/kprintf.h : le printf du noyau (écran + port série)
#ifndef KPRINTF_H
#define KPRINTF_H

// Formats : %s %c %d %u %x %p %%, avec l pour 64 bits (%ld %lu %lx), une
// largeur (%8u), des zéros devant (%016lx) ou un alignement à gauche (%-10s).
// L'attribut demande à gcc de vérifier les arguments, comme pour printf.
__attribute__((format(printf, 1, 2))) void kprintf(const char *format, ...);

// Erreur dont on ne peut pas se remettre : message en rouge, puis arrêt
__attribute__((noreturn, format(printf, 1, 2))) void panic(const char *format, ...);

// Le début commun d'un plantage : arrête les autres processeurs, et permet
// d'afficher même si l'un d'eux tenait le verrou de l'affichage. Si un
// plantage est déjà en cours, arrête aussi celui-ci.
void panic_begin(void);
int panic_in_progress(void);

#endif
