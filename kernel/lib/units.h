// kernel/lib/units.h : afficher une grandeur avec l'unité qui convient
#ifndef UNITS_H
#define UNITS_H

#include <stdint.h>

// Affiche une fréquence donnée en hertz : « 100 MHz », « 62.54 MHz », « 3.2 GHz »
void print_frequency(uint64_t hertz);

// Affiche une taille donnée en octets : « 64 KB », « 503.63 MB », « 16 GB ».
// Comme souvent en mémoire, 1 KB = 1024 octets, 1 MB = 1024 KB...
void print_size(uint64_t bytes);

// Même chose pour un tableau : largeur fixe, virgules les unes sous les autres
void print_size_column(uint64_t bytes);

#endif
