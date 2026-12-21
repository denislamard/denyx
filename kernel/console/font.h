// kernel/console/font.h : les dessins des caractères
#ifndef FONT_H
#define FONT_H

#include <stdint.h>

#define GLYPH_W 8           // un caractère : 8 pixels de large, 16 de haut
#define GLYPH_H 16

// À appeler avant les deux autres. Renvoie combien de caractères sont connus.
int font_init(void);

// Numéro du dessin d'un caractère Unicode. 0, un « ? » en négatif, s'il est absent.
uint16_t font_glyph(uint32_t unicode);

// Les 16 lignes d'un dessin : 1 octet par ligne, bit 7 = pixel de gauche
const uint8_t *font_bitmap(uint16_t glyph, int bold);

#endif
