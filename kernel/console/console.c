// kernel/console/console.c : du texte à l'écran, pixel par pixel
//
// L'écran est découpé en cases. On garde en mémoire ce que contient chaque case, pour
// ne jamais RELIRE le framebuffer : sur un vrai PC, c'est très lent. Écrire, défiler
// ou changer de console ne touche que cette mémoire. `shown` dit ce qui est vraiment à
// l'écran : console_draw le compare et ne dessine que les différences.
#include "console/console.h"
#include "console/font.h"
#include "error_codes.h"
#include "lib/kprintf.h"
#include "lib/memory.h"
#include "mm/heap.h"

#define MAX_COLUMNS 320     // 2559 pixels, la plus grande largeur sans grossir
#define MAX_ROWS    200
#define MIN_COLUMNS 160
#define MAX_NUMBERS 8       // dans une séquence
#define MAX_IMAGES  32
#define IMAGE_SCREENS 4     // les images gardées ne dépassent pas, ensemble, 4 écrans

// IMAGE : la case montre un morceau d'image. UNKNOWN : on ne sait plus ce que l'écran
// montre là, il faudra la redessiner.
enum { BOLD = 1, UNDERLINED = 2, CURSOR = 4, IMAGE = 8, UNKNOWN = 16 };

struct cell {
    uint16_t glyph;         // IMAGE : le numéro de la case dans son image
    uint8_t colors;         // le texte, plus 16 fois le fond ; IMAGE : le numéro de l'image
    uint8_t style;
};
#define NORMAL_COLORS (WHITE | BLACK << 4)

struct console {
    struct cell *cells;                 // 0 = pas de mémoire, ou pas d'écran
    struct cell *other;                 // le second écran, échangé avec cells
    int second;                         // le second est en service
    uint32_t col, row, first_col, first_row, saved_col, saved_row;
    uint8_t text, paper, style, reversed;
    int cursor_wanted;
    uint32_t drawn_cursor;              // la ligne où il a été dessiné
    // Une séquence en cours de lecture
    enum { TEXT, ESCAPE, NUMBERS, IGNORED } state;
    uint32_t numbers[MAX_NUMBERS];
    int index, private;
    // Un caractère en cours de lecture
    uint32_t unicode, smallest;
    int remaining;                      // octets encore attendus
};

// Une image découpée en cases, comptées de gauche à droite puis de haut en bas : la
// case n° g est à la colonne g % columns et à la ligne g / columns de l'image. Il y en
// a moins de 65536, puisque l'image tient dans l'écran.
struct image {
    uint32_t *pixels;                   // 0 = ce numéro est libre
    uint32_t width, height;             // en pixels
    uint32_t columns;                   // en cases
    uint64_t age;                       // la plus ancienne a le plus petit
};

static struct image images[MAX_IMAGES];
static uint64_t images_put;             // combien ont été posées depuis le démarrage

// L'image que montre une case, ou 0. Le numéro est vérifié à chaque fois : une case
// abîmée ne doit jamais envoyer le noyau lire ou écrire hors du tableau.
static struct image *image_of(const struct cell *cell)
{
    if (!(cell->style & IMAGE) || cell->colors >= MAX_IMAGES || !images[cell->colors].pixels)
        return 0;
    return &images[cell->colors];
}

static struct console consoles[CONSOLE_COUNT];
static struct cell first_cells[MAX_ROWS * MAX_COLUMNS];     // avant kmalloc
static struct cell shown[MAX_ROWS * MAX_COLUMNS];
static int active;
static uint32_t dirty_first = MAX_ROWS, dirty_last;         // lignes à comparer

static uint8_t *screen;             // 0 = pas d'écran
static uint32_t pitch;              // octets entre deux lignes de pixels
static uint32_t scale;              // 1 pixel de la police = scale² à l'écran
static uint32_t columns, rows;
static struct cell blank;

int (*console_of_caller)(void);

static int swap_red_blue;           // l'écran veut le bleu en premier
static uint32_t palette[16];
static const uint32_t rgb[16] = {   // 0xRRVVBB
    0x000000, 0xFF5050, 0x50D070, 0xF0D050, 0x60A8FF, 0xD080E0, 0x50C8D0, 0xE6E6E6,
    0x909090, 0xFF9090, 0x90F0A0, 0xFFF090, 0xA0D0FF, 0xF0B0FF, 0x90F0F0, 0xFFFFFF,
};

// ── Dessiner ──

// La ligne de pixels n° y d'une case d'image. La dernière colonne et la dernière ligne
// de cases ne sont pas toujours pleines : au-delà du bord de l'image, du noir.
static volatile uint32_t *draw_image_line(volatile uint32_t *pixel, const struct cell *b,
                                          uint32_t y)
{
    const struct image *i = image_of(b);
    uint32_t width = GLYPH_W * scale, count = 0;
    const uint32_t *from = 0;
    if (i) {
        uint32_t x = b->glyph % i->columns * width;
        uint32_t line = b->glyph / i->columns * GLYPH_H * scale + y;
        if (line < i->height && x < i->width) {
            count = i->width - x;
            from = i->pixels + (uint64_t)line * i->width + x;
        }
    }
    int cursor = b->style & CURSOR && y / scale >= GLYPH_H - 2;
    for (uint32_t p = 0; p < width; p++)
        *pixel++ = cursor ? palette[WHITE] : p < count ? from[p] : palette[BLACK];
    return pixel;
}

// Des cases qui se suivent, une ligne de pixels après l'autre : l'écran reçoit les
// pixels dans l'ordre, ce que le processeur sait regrouper
static void draw_cells(uint32_t l, uint32_t from, uint32_t to)
{
    const struct cell *cells = shown + l * columns;
    uint8_t *line = screen + (uint64_t)l * GLYPH_H * scale * pitch + from * GLYPH_W * scale * 4;
    for (uint32_t y = 0; y < GLYPH_H * scale; y++, line += pitch) {
        volatile uint32_t *pixel = (volatile uint32_t *)line;
        uint32_t font_line = y / scale;
        for (uint32_t c = from; c < to; c++) {
            const struct cell *b = &cells[c];
            if (b->style & IMAGE) {
                pixel = draw_image_line(pixel, b, y);
                continue;
            }
            uint32_t ink = palette[b->colors & 15], paper = palette[b->colors >> 4];
            uint8_t bits = font_bitmap(b->glyph, b->style & BOLD)[font_line];
            if ((b->style & CURSOR && font_line >= GLYPH_H - 2)
                || (b->style & UNDERLINED && font_line == GLYPH_H - 2))
                bits = 0xFF;
            for (int x = 7; x >= 0; x--)
                for (uint32_t e = 0; e < scale; e++)
                    *pixel++ = bits >> x & 1 ? ink : paper;
        }
    }
}

static int same(struct cell a, struct cell b)
{
    return a.glyph == b.glyph && a.colors == b.colors && a.style == b.style;
}

static void touch(uint32_t first, uint32_t last)
{
    if (first < dirty_first)
        dirty_first = first;
    if (last > dirty_last)
        dirty_last = last;
}

void console_draw(void)
{
    struct console *k = &consoles[active];
    if (!screen || !k->cells)
        return;
    touch(k->drawn_cursor, k->drawn_cursor);
    touch(k->row, k->row);
    k->drawn_cursor = k->row;
    uint32_t cursor_col = k->col < columns ? k->col : columns - 1;
    for (uint32_t l = dirty_first; l <= dirty_last; l++) {
        uint32_t from = 0, to = 0;      // des cases à dessiner ensemble
        for (uint32_t c = 0; c < columns; c++) {
            struct cell wanted = k->cells[l * columns + c];
            if (k->cursor_wanted && l == k->row && c == cursor_col)
                wanted.style |= CURSOR;
            if (same(wanted, shown[l * columns + c]))
                continue;
            shown[l * columns + c] = wanted;
            if (c != to) {
                draw_cells(l, from, to);
                from = c;
            }
            to = c + 1;
        }
        draw_cells(l, from, to);
    }
    dirty_first = MAX_ROWS;
    dirty_last = 0;
    // Le processeur regroupe les pixels avant de les envoyer : les faire partir
    __asm__ volatile ("sfence" : : : "memory");
}

int console_active(void)
{
    return __atomic_load_n(&active, __ATOMIC_ACQUIRE);
}

void console_show(int console)
{
    if (console < 0 || console >= CONSOLE_COUNT || (screen && !consoles[console].cells))
        return;
    __atomic_store_n(&active, console, __ATOMIC_RELEASE);
    if (screen)
        touch(0, rows - 1);
    console_draw();
}

// ── Préparer ──
static void clear(struct cell *cells)
{
    for (uint32_t i = 0; i < columns * rows; i++)
        cells[i] = blank;
}

static void reset(struct console *k)
{
    k->text = WHITE;
    k->paper = BLACK;
    k->style = k->reversed = 0;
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

    swap_red_blue = bi->format == PIXEL_BGRX;
    for (int i = 0; i < 16; i++) {
        uint32_t r = rgb[i] >> 16, v = rgb[i] >> 8 & 255, b = rgb[i] & 255;
        // BGRX : le bleu est le premier octet, donc le poids faible
        palette[i] = swap_red_blue ? r << 16 | v << 8 | b : b << 16 | v << 8 | r;
    }

    font_init();
    blank = (struct cell){ font_glyph(' '), NORMAL_COLORS, 0 };
    for (int i = 0; i < CONSOLE_COUNT; i++)
        reset(&consoles[i]);
    consoles[0].cells = first_cells;
    clear(first_cells);
    clear(shown);

    screen = (uint8_t *)bi->screen;
    for (uint32_t y = 0; y < bi->height; y++) {
        volatile uint32_t *line = (volatile uint32_t *)(screen + (uint64_t)y * pitch);
        for (uint32_t x = 0; x < bi->width; x++)
            line[x] = 0;
    }
}

void console_init_others(void)
{
    uint64_t size = columns * rows * sizeof(struct cell);
    for (int i = 0; screen && i < CONSOLE_COUNT; i++) {
        struct console *k = &consoles[i];
        if (!k->cells && (k->cells = kmalloc(size)))
            clear(k->cells);
        // Sans lui, less écrit sur le premier écran. À effacer tout de suite, comme
        // l'autre : kmalloc ne vide pas la mémoire, et sur un vrai PC elle contient
        // n'importe quoi, que la recherche des images prendrait pour des cases.
        if ((k->other = kmalloc(size)))
            clear(k->other);
    }
}

void console_set_screen(void *address)
{
    if (screen)
        screen = address;
}

int console_current(void)
{
    return panic_in_progress() ? console_active() : console_of_caller ? console_of_caller() : 0;
}

void console_set_color(enum color c)
{
    struct console *k = &consoles[console_current()];
    reset(k);
    k->text = (uint8_t)c;
}

void console_size(uint32_t *c, uint32_t *l, uint32_t *e)
{
    *c = columns;
    *l = rows;
    *e = scale;
}

void console_cell_size(uint32_t *width, uint32_t *height)
{
    *width = screen ? GLYPH_W * scale : 0;
    *height = screen ? GLYPH_H * scale : 0;
}

// ── Écrire dans la mémoire d'une console ──
static void mark(const struct console *k, uint32_t first, uint32_t last)
{
    if (k == &consoles[active])
        touch(first, last);
}

static struct cell new_cell(const struct console *k, uint16_t glyph)
{
    uint8_t text = k->reversed ? k->paper : k->text, paper = k->reversed ? k->text : k->paper;
    return (struct cell){ glyph, (uint8_t)(text | paper << 4), k->style };
}

static void erase(struct console *k, uint32_t l, uint32_t from, uint32_t to)
{
    // Avec le fond actuel, comme les autres terminaux
    struct cell empty = { blank.glyph, (uint8_t)(WHITE | k->paper << 4), 0 };
    for (uint32_t c = from; c < to; c++)
        k->cells[l * columns + c] = empty;
    mark(k, l, l);
}

static void newline(struct console *k)
{
    k->col = 0;
    if (++k->row < rows)
        return;
    k->row = rows - 1;
    for (uint32_t l = 0; l + 1 < rows; l++)
        memcpy(k->cells + l * columns, k->cells + (l + 1) * columns, columns * sizeof(struct cell));
    for (uint32_t c = 0; c < columns; c++)
        k->cells[k->row * columns + c] = blank;
    mark(k, 0, rows - 1);
}

static void put_char(struct console *k, uint32_t unicode)
{
    switch (unicode) {
    case '\n':
        newline(k);
        return;
    case '\r':
        k->col = 0;
        return;
    case '\b':                          // recule d'une case, sans effacer
        if (k->col > 0)
            k->col--;
        else if (k->row > 0)
            k->row--, k->col = columns - 1;
        return;
    case '\t':
        do
            put_char(k, ' ');
        while (k->col % 8);
        return;
    }
    // On ne passe à la ligne qu'au caractère suivant : une ligne pleine suivie
    // de \n ne laisse pas de ligne vide
    if (k->col == columns)
        newline(k);
    k->cells[k->row * columns + k->col++] = new_cell(k, font_glyph(unicode));
    mark(k, k->row, k->row);
}

// ── Les images ──

// Appelle `work` pour chaque case d'image de chaque console, second écran compris
static void for_each_image_cell(void (*work)(struct cell *cell, void *argument), void *argument)
{
    for (int n = 0; n < 2 * CONSOLE_COUNT; n++) {
        struct cell *cells = n % 2 ? consoles[n / 2].other : consoles[n / 2].cells;
        for (uint32_t i = 0; cells && i < columns * rows; i++)
            if (cells[i].style & IMAGE)
                work(&cells[i], argument);
    }
}

static void note_used(struct cell *cell, void *used)
{
    struct image *i = image_of(cell);
    if (i)
        ((uint8_t *)used)[i - images] = 1;
}

static void forget(struct cell *cell, void *image)
{
    if (image_of(cell) == image)
        *cell = blank;
}

// Tous les pixels que la console accepte de garder
static uint64_t most_pixels(void)
{
    return (uint64_t)IMAGE_SCREENS * columns * rows * GLYPH_W * GLYPH_H * scale * scale;
}

uint32_t *console_retire_image(uint64_t wanted)
{
    if (!screen)
        return 0;
    uint8_t used[MAX_IMAGES] = { 0 };
    for_each_image_cell(note_used, used);

    // Une image que plus aucune case ne montre : le texte l'a recouverte ou poussée
    // hors de l'écran. Sinon la plus ancienne, s'il n'y a plus de numéro ou de place.
    struct image *gone = 0, *oldest = 0;
    uint64_t kept = wanted;
    int free_numbers = 0;
    for (struct image *i = images; i < images + MAX_IMAGES && !gone; i++) {
        if (!i->pixels)
            free_numbers++;
        else if (!used[i - images])
            gone = i;
        else {
            kept += (uint64_t)i->width * i->height;
            if (!oldest || i->age < oldest->age)
                oldest = i;
        }
    }
    if (!gone && (!free_numbers || kept > most_pixels()))
        gone = oldest;
    if (!gone)
        return 0;

    for_each_image_cell(forget, gone);
    // Son numéro resservira : l'écran ne doit pas passer pour être déjà à jour
    for (uint32_t i = 0; i < columns * rows; i++)
        if (image_of(&shown[i]) == gone)
            shown[i].style = UNKNOWN;
    touch(0, rows - 1);
    uint32_t *pixels = gone->pixels;
    gone->pixels = 0;
    return pixels;
}

int console_put_image(int console, uint32_t *pixels, uint32_t width, uint32_t height)
{
    struct console *k = &consoles[console];
    if (!screen || !k->cells)
        return ERROR_NOT_CONSOLE;
    uint32_t cell_width = GLYPH_W * scale, cell_height = GLYPH_H * scale;
    if (!width || !height || width > columns * cell_width || height > rows * cell_height)
        return ERROR_INVALID;
    // Un numéro libre, et de la place. console_retire_image vient d'y veiller, mais un
    // autre processeur a pu poser son image entre-temps : il faudra recommencer.
    struct image *i = 0;
    uint64_t kept = (uint64_t)width * height;
    for (struct image *other = images; other < images + MAX_IMAGES; other++) {
        if (other->pixels)
            kept += (uint64_t)other->width * other->height;
        else if (!i)
            i = other;
    }
    if (!i || kept > most_pixels())
        return ERROR_BUSY;

    // Dans l'ordre de l'écran une fois pour toutes : dessiner sera une simple copie
    for (uint64_t p = 0; swap_red_blue && p < (uint64_t)width * height; p++)
        pixels[p] = (pixels[p] & 0xFF) << 16 | (pixels[p] & 0xFF00) | (pixels[p] >> 16 & 0xFF);
    *i = (struct image){ pixels, width, height, (width + cell_width - 1) / cell_width,
                         ++images_put };

    uint32_t image_rows = (height + cell_height - 1) / cell_height;
    uint32_t left = k->col < columns ? k->col : columns - 1, last = k->row;
    for (uint32_t r = 0; r < image_rows && k->row + r < rows; r++) {
        for (uint32_t c = 0; c < i->columns && left + c < columns; c++)
            k->cells[(k->row + r) * columns + left + c]
                = (struct cell){ (uint16_t)(r * i->columns + c), (uint8_t)(i - images), IMAGE };
        last = k->row + r;
    }
    mark(k, k->row, last);
    return 0;
}

// ── Les séquences ──
static void set_style(struct console *k)
{
    for (int i = 0; i <= k->index; i++) {
        uint32_t n = k->numbers[i];
        if (n == 0)
            reset(k);
        else if (n == 1)
            k->style |= BOLD;
        else if (n == 4)
            k->style |= UNDERLINED;
        else if (n == 7)
            k->reversed = 1;
        else if (n == 22)
            k->style &= (uint8_t)~BOLD;
        else if (n == 24)
            k->style &= (uint8_t)~UNDERLINED;
        else if (n == 27)
            k->reversed = 0;
        else if (n >= 30 && n <= 37)
            k->text = (uint8_t)(n - 30);
        else if (n == 39)
            k->text = WHITE;
        else if (n >= 40 && n <= 47)
            k->paper = (uint8_t)(n - 40);
        else if (n == 49)
            k->paper = BLACK;
        else if (n >= 90 && n <= 97)
            k->text = (uint8_t)(n - 90 + 8);
        else if (n >= 100 && n <= 107)
            k->paper = (uint8_t)(n - 100 + 8);
        else if (n == 38 || n == 48)    // 256 couleurs ou plus : nous ne les avons pas
            i += i < k->index && k->numbers[i + 1] == 5 ? 2 : 4;
    }
}

static void use_second_screen(struct console *k, int wanted)
{
    if (wanted == k->second || !k->other)
        return;
    struct cell *cells = k->cells;
    k->cells = k->other;
    k->other = cells;
    k->second = wanted;
    if (wanted) {
        k->first_col = k->col;
        k->first_row = k->row;
        clear(k->cells);
    }
    k->col = wanted ? 0 : k->first_col;
    k->row = wanted ? 0 : k->first_row;
    reset(k);
    mark(k, 0, rows - 1);
}

static uint32_t limit(uint32_t n, uint32_t count)       // de 1 à count, vers 0 à count - 1
{
    return (n < 1 ? 1 : n < count ? n : count) - 1;
}

static void run_sequence(struct console *k, char letter)
{
    uint32_t first = k->numbers[0], n = first ? first : 1;
    uint32_t here = k->col < columns ? k->col : columns - 1;
    if (k->private) {
        int on = letter == 'h';
        if (first == 25 && (on || letter == 'l'))
            k->cursor_wanted = on;
        if (first == 1049 && (on || letter == 'l'))
            use_second_screen(k, on);
        return;
    }
    switch (letter) {
    case 'A': k->row -= n < k->row ? n : k->row; break;
    case 'B': k->row = n < rows - 1 - k->row ? k->row + n : rows - 1; break;
    case 'C': k->col = n < columns - 1 - here ? here + n : columns - 1; break;
    case 'D': k->col = here - (n < here ? n : here); break;
    case 'G': k->col = limit(n, columns); break;
    case 'd': k->row = limit(n, rows); break;
    case 'H': case 'f':
        k->row = limit(n, rows);
        k->col = limit(k->index ? k->numbers[1] : 1, columns);
        break;
    case 'J':
        if (first == 0)
            erase(k, k->row, k->col, columns);
        if (first == 1)
            erase(k, k->row, 0, here + 1);
        for (uint32_t l = 0; l < rows; l++)
            if (first == 2 || (first == 0 && l > k->row) || (first == 1 && l < k->row))
                erase(k, l, 0, columns);
        break;
    case 'K':
        erase(k, k->row, first ? 0 : k->col, first == 1 ? here + 1 : columns);
        break;
    case 's':
        k->saved_col = k->col;
        k->saved_row = k->row;
        break;
    case 'u':
        k->col = k->saved_col;
        k->row = k->saved_row;
        break;
    case 'm': set_style(k); break;
    }
}

// Renvoie 1 si cet octet fait partie d'une séquence
static int read_sequence(struct console *k, char byte)
{
    if (k->state == TEXT) {
        if (byte != 27)
            return 0;
        k->state = ESCAPE;
    } else if (k->state == ESCAPE) {
        k->state = byte == '[' ? NUMBERS : TEXT;
        k->index = k->private = 0;
        k->numbers[0] = 0;
    } else if (byte >= '0' && byte <= '9') {
        if (k->numbers[k->index] < 10000)
            k->numbers[k->index] = k->numbers[k->index] * 10 + (uint32_t)(byte - '0');
    } else if (byte == ';') {
        if (k->index + 1 < MAX_NUMBERS)
            k->numbers[++k->index] = 0;
        else
            k->state = IGNORED;         // trop longue : la lire sans la suivre
    } else if (byte == '?')
        k->private = 1;
    else if (byte >= '@' || byte < ' ') {       // une lettre la termine
        if (k->state == NUMBERS)
            run_sequence(k, byte);
        k->state = TEXT;
    }
    return 1;
}

// UTF-8 : un caractère occupe 1 à 4 octets. Le premier annonce la longueur
// (110xxxxx = 2, 1110xxxx = 3, 11110xxx = 4), les suivants sont 10xxxxxx. Ce qui ne
// suit pas cette règle devient U+FFFD, le « ? » en négatif.
#define REPLACEMENT 0xFFFD

static void put_byte(struct console *k, char byte)
{
    uint8_t o = (uint8_t)byte;
    if ((o & 0xC0) == 0x80 && k->remaining > 0) {
        k->unicode = k->unicode << 6 | (o & 0x3F);
        if (--k->remaining == 0)        // écrit avec plus d'octets qu'il n'en faut ?
            put_char(k, k->unicode < k->smallest ? REPLACEMENT : k->unicode);
        return;
    }
    if (k->remaining > 0) {             // caractère interrompu
        k->remaining = 0;
        put_char(k, REPLACEMENT);
    }
    if (o < 0x80)
        put_char(k, o);
    else if ((o & 0xE0) == 0xC0)
        k->unicode = o & 0x1F, k->remaining = 1, k->smallest = 0x80;
    else if ((o & 0xF0) == 0xE0)
        k->unicode = o & 0x0F, k->remaining = 2, k->smallest = 0x800;
    else if ((o & 0xF8) == 0xF0)
        k->unicode = o & 0x07, k->remaining = 3, k->smallest = 0x10000;
    else
        put_char(k, REPLACEMENT);
}

void console_putc(int console, char byte)
{
    struct console *k = &consoles[console];
    if (screen && k->cells && !read_sequence(k, byte))
        put_byte(k, byte);
}
