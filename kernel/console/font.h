// kernel/console/font.h : les dessins des caractères
#ifndef FONT_H
#define FONT_H

#include <stdint.h>

#define GLYPH_W 8           // un caractère : 8 pixels de large, 16 de haut
#define GLYPH_H 16

// Numéro du dessin d'un caractère Unicode (celui de « ? » s'il est absent)
uint8_t font_glyph(uint32_t unicode);

// Les 16 lignes d'un dessin : 1 octet par ligne, bit 7 = pixel de gauche
const uint8_t *font_bitmap(uint8_t glyph);

#endif
