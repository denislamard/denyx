// kernel/console/console.c : du texte à l'écran, pixel par pixel
//
// L'écran est découpé en cases. On garde en mémoire ce que contient chaque
// case, pour ne jamais RELIRE le framebuffer : sur un vrai PC, c'est très
// lent. Pour défiler, on compare chaque case à celle du dessous et on ne
// redessine que les différences.
#include "console/console.h"
#include "console/font.h"

#define MAX_COLUMNS 320     // 2559 pixels, la plus grande largeur sans grossir
#define MAX_ROWS    200
#define MIN_COLUMNS 160

struct cell {
    uint8_t glyph, color;
};

static struct cell cells[MAX_ROWS][MAX_COLUMNS];
static uint8_t *screen;             // 0 = pas d'écran
static uint32_t pitch;              // octets entre deux lignes de pixels
static uint32_t scale;              // 1 pixel de la police = scale² à l'écran
static uint32_t columns, rows, col, row;
static uint8_t blank, color;
static uint32_t palette[6];

static const uint32_t rgb[6] = {    // 0xRRVVBB, dans l'ordre de enum color
    0xE6E6E6, 0x909090, 0x50D070, 0xF0D050, 0xFF5050, 0x60A8FF,
};

static void draw_cell(uint32_t l, uint32_t c)
{
    const struct cell *b = &cells[l][c];
    const uint8_t *bitmap = font_bitmap(b->glyph);
    uint32_t ink = palette[b->color];
    uint8_t *p = screen + (uint64_t)l * GLYPH_H * scale * pitch + c * GLYPH_W * scale * 4;

    for (uint32_t y = 0; y < GLYPH_H * scale; y++, p += pitch) {
        uint8_t bits = bitmap[y / scale];
        volatile uint32_t *pixel = (volatile uint32_t *)p;
        for (int x = 7; x >= 0; x--)
            for (uint32_t e = 0; e < scale; e++)
                *pixel++ = bits >> x & 1 ? ink : 0;
    }
}

static void set_cell(uint32_t l, uint32_t c, struct cell b)
{
    if (cells[l][c].glyph == b.glyph && cells[l][c].color == b.color)
        return;
    cells[l][c] = b;
    draw_cell(l, c);
}

static void newline(void)
{
    col = 0;
    if (++row < rows)
        return;
    row = rows - 1;
    for (uint32_t l = 0; l + 1 < rows; l++)
        for (uint32_t c = 0; c < columns; c++)
            set_cell(l, c, cells[l + 1][c]);
    for (uint32_t c = 0; c < columns; c++)
        set_cell(row, c, (struct cell){ blank, WHITE });
}

void console_init(const struct boot_info *bi)
{
    if (bi->format == PIXEL_NONE)
        return;
    pitch = bi->pitch;

    // Un caractère de 8 pixels est minuscule sur un écran très fin : on
    // grossit, en gardant au moins 160 colonnes (1 en 1920, 2 en 2560, 3 en
    // 3840). Pour un texte plus gros, baisser MIN_COLUMNS.
    scale = bi->width / (MIN_COLUMNS * GLYPH_W);
    if (scale == 0)
        scale = 1;
    columns = bi->width / (GLYPH_W * scale);
    rows = bi->height / (GLYPH_H * scale);
    if (columns > MAX_COLUMNS)
        columns = MAX_COLUMNS;
    if (rows > MAX_ROWS)
        rows = MAX_ROWS;
    if (columns == 0 || rows == 0)
        return;

    for (int i = 0; i < 6; i++) {
        uint32_t r = rgb[i] >> 16, v = rgb[i] >> 8 & 255, b = rgb[i] & 255;
        // BGRX : le bleu est le premier octet, donc le poids faible
        palette[i] = bi->format == PIXEL_BGRX ? r << 16 | v << 8 | b : b << 16 | v << 8 | r;
    }

    blank = font_glyph(' ');
    for (uint32_t l = 0; l < rows; l++)
        for (uint32_t c = 0; c < columns; c++)
            cells[l][c] = (struct cell){ blank, WHITE };

    screen = (uint8_t *)bi->screen;
    for (uint32_t y = 0; y < bi->height; y++) {
        volatile uint32_t *line = (volatile uint32_t *)(screen + (uint64_t)y * pitch);
        for (uint32_t x = 0; x < bi->width; x++)
            line[x] = 0;
    }
}

void console_set_screen(void *address)
{
    if (screen)
        screen = address;
}

void console_set_color(enum color c)
{
    color = c;
}

void console_size(uint32_t *c, uint32_t *l, uint32_t *e)
{
    *c = columns;
    *l = rows;
    *e = scale;
}

static void put_char(uint32_t unicode)
{
    switch (unicode) {
    case '\n':
        newline();
        return;
    case '\r':
        col = 0;
        return;
    case '\b':                          // recule d'une case, sans effacer
        if (col > 0)
            col--;
        else if (row > 0)
            row--, col = columns - 1;
        return;
    case '\t':
        do
            put_char(' ');
        while (col % 8);
        return;
    }
    // On ne passe à la ligne qu'au caractère suivant : une ligne pleine suivie
    // de \n ne laisse pas de ligne vide
    if (col == columns)
        newline();
    set_cell(row, col++, (struct cell){ font_glyph(unicode), color });
}

// UTF-8 : un caractère occupe 1 à 4 octets. Le premier annonce la longueur
// (110xxxxx = 2, 1110xxxx = 3, 11110xxx = 4), les suivants sont 10xxxxxx.
void console_putc(char byte)
{
    static uint32_t unicode;
    static int remaining;           // octets encore attendus
    uint8_t o = (uint8_t)byte;

    if (!screen)
        return;
    if ((o & 0xC0) == 0x80 && remaining > 0) {
        unicode = unicode << 6 | (o & 0x3F);
        if (--remaining == 0)
            put_char(unicode);
        return;
    }
    if (remaining > 0) {            // séquence interrompue
        remaining = 0;
        put_char('?');
    }
    if (o < 0x80)
        put_char(o);
    else if ((o & 0xE0) == 0xC0)
        unicode = o & 0x1F, remaining = 1;
    else if ((o & 0xF0) == 0xE0)
        unicode = o & 0x0F, remaining = 2;
    else if ((o & 0xF8) == 0xF0)
        unicode = o & 0x07, remaining = 3;
    else
        put_char('?');
}
