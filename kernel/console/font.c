// kernel/console/font.c : la police Terminus 8x16, au format PSF
//
// PSF est le format des polices de la console Linux. Le fichier contient :
//   4 octets            en-tête : 0x36 0x04, mode, hauteur (16)
//   256 x 16 octets     les dessins
//   une suite de u16    pour chaque dessin, les caractères Unicode qu'il
//                       représente, puis 0xFFFF
// Les 256 dessins couvrent les langues d'Europe de l'Ouest, accents compris.
//
// Origine : terminus16.psf est Lat15-Terminus16.psf.gz (décompressé) du paquet
// Ubuntu console-setup-linux, dont la notice déclare les polices de console
// dans le domaine public.
#include "console/font.h"

// .incbin recopie un fichier tel quel dans le noyau
__asm__ (
    ".pushsection .rodata\n"
    ".balign 2\n"
    "psf_start: .incbin \"console/terminus16.psf\"\n"
    "psf_end:\n"
    ".popsection\n"
);
extern const uint8_t psf_start[], psf_end[];

#define HEADER_SIZE 4
#define GLYPH_COUNT 256
#define LIST_END    0xFFFF

static int find_glyph(uint32_t unicode)
{
    const uint16_t *u = (const uint16_t *)(psf_start + HEADER_SIZE + GLYPH_COUNT * GLYPH_H);
    for (int g = 0; u < (const uint16_t *)psf_end && g < GLYPH_COUNT; u++) {
        if (*u == LIST_END)
            g++;
        else if (*u == unicode)
            return g;
    }
    return -1;
}

uint8_t font_glyph(uint32_t unicode)
{
    int g = find_glyph(unicode);
    return (uint8_t)(g >= 0 ? g : find_glyph('?'));
}

const uint8_t *font_bitmap(uint8_t glyph)
{
    return psf_start + HEADER_SIZE + glyph * GLYPH_H;
}
