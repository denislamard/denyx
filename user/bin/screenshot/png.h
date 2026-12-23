// png.h : écrire une image au format PNG
#ifndef PNG_H
#define PNG_H

#include <stdint.h>
#include <stdio.h>

// Écrit l'image dans ce fichier ouvert. pixels : width × height pixels de 4 octets
// (rouge, vert, bleu, puis un octet ignoré), ligne après ligne en partant du haut.
// Renvoie 0, ou -1 avec errno.
int png_write(FILE *file, const uint8_t *pixels, int width, int height);

#endif
