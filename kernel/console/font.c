// kernel/console/font.c : la police Terminus 8x16, en normal et en gras
//
// Elle couvre les langues d'Europe (latin, grec, cyrillique), l'hébreu, le vietnamien,
// les cadres et quelques symboles. merge_fonts.py a fabriqué les deux fichiers, et
// explique leur format. Les dessins y sont dans le même ordre.
//
// Origine : les polices Terminus16 et TerminusBold16 du paquet Ubuntu
// console-setup-linux, dont la notice déclare les polices de console dans le domaine
// public.
#include "console/font.h"

// .incbin recopie un fichier tel quel dans le noyau
__asm__ (
    ".pushsection .rodata\n"
    ".balign 4\n"
    "font_normal: .incbin \"console/terminus16.psf\"\n"
    "font_normal_end:\n"
    ".balign 4\n"
    "font_bold: .incbin \"console/terminus16-bold.psf\"\n"
    ".popsection\n"
);
extern const uint8_t font_normal[], font_normal_end[], font_bold[];

#define HEADER_SIZE 32
#define GLYPH_COUNT 16                  // où est ce nombre dans l'en-tête
#define LIST_END    0xFF

// Tous les caractères de la police sont avant U+2700
static uint16_t glyphs[0x2700];

int font_init(void)
{
    uint32_t count = *(const uint32_t *)(font_normal + GLYPH_COUNT), known = 0;
    const uint8_t *s = font_normal + HEADER_SIZE + count * GLYPH_H;
    for (uint32_t g = 0; s < font_normal_end; ) {
        if (*s == LIST_END) {
            g++;
            s++;
            continue;
        }
        // UTF-8, forcément correct ici : 1 à 3 octets
        uint32_t c = *s++;
        int more = c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        c &= more == 2 ? 0x0F : more ? 0x1F : 0x7F;
        while (more--)
            c = c << 6 | (*s++ & 0x3F);
        if (c < sizeof(glyphs) / sizeof(glyphs[0]) && g) {
            glyphs[c] = (uint16_t)g;
            known++;
        }
    }
    return (int)known;
}

uint16_t font_glyph(uint32_t unicode)
{
    return unicode < sizeof(glyphs) / sizeof(glyphs[0]) ? glyphs[unicode] : 0;
}

const uint8_t *font_bitmap(uint16_t glyph, int bold)
{
    return (bold ? font_bold : font_normal) + HEADER_SIZE + glyph * GLYPH_H;
}
