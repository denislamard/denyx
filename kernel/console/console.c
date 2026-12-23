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
#define MAX_NUMBERS 16      // dans une séquence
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
    // Ce que demandent les programmes en plein écran (vim, less, top), ici ou à travers
    // ssh. Tout à zéro, c'est l'état normal.
    uint32_t top, bottom;               // seules les lignes top à bottom - 1 défilent ;
                                        // bottom 0 : tout l'écran
    uint8_t insert;                     // écrire pousse la fin de la ligne vers la droite
    uint8_t no_wrap;                    // au bord droit, rester sur la dernière colonne
    uint8_t frames[2], shifted;         // deux jeux de caractères, G0 et G1 : 1 = les
                                        // lettres deviennent des morceaux de cadre ;
                                        // shifted : G1 est en service
    // ESC 7 retient aussi l'allure du texte, que ESC 8 rétablit avec la position
    uint8_t saved_text, saved_paper, saved_style, saved_reversed, saved_frames[2], saved_shifted;
    uint32_t last;                      // le dernier caractère écrit, pour le répéter
    int cursor_wanted;
    uint32_t drawn_cursor;              // la ligne où il a été dessiné
    // Une séquence en cours de lecture. CHARSET : après « ESC ( », il reste un octet.
    // STRING : un texte qui n'est pas pour l'écran (le titre d'une fenêtre), jusqu'à sa fin.
    enum { TEXT, ESCAPE, NUMBERS, IGNORED, CHARSET, STRING, STRING_ESCAPE } state;
    uint32_t numbers[MAX_NUMBERS];
    int index;
    char private;                       // « ? », « > », « < » ou « = » après « ESC [ », sinon 0
    char between;                       // un signe juste avant la lettre (« ESC [ ! p »)
    uint32_t string_length;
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
static uint32_t screen_width, screen_height;    // en pixels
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
// pixels dans l'ordre, ce que le processeur sait regrouper. `line` est l'adresse du
// premier pixel de la première case, et `line_pitch` le nombre d'octets jusqu'à la ligne
// de pixels suivante : dans l'écran, ou dans la mémoire d'une capture.
static void draw_cells_at(const struct cell *cells, uint32_t count, uint8_t *line,
                          uint32_t line_pitch)
{
    for (uint32_t y = 0; y < GLYPH_H * scale; y++, line += line_pitch) {
        volatile uint32_t *pixel = (volatile uint32_t *)line;
        uint32_t font_line = y / scale;
        for (const struct cell *b = cells; b < cells + count; b++) {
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

// Les cases `from` à `to` de la ligne l, telles que `shown` les décrit, vers l'écran
static void draw_cells(uint32_t l, uint32_t from, uint32_t to)
{
    uint8_t *line = screen + (uint64_t)l * GLYPH_H * scale * pitch + from * GLYPH_W * scale * 4;
    draw_cells_at(shown + l * columns + from, to - from, line, pitch);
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
    screen_width = bi->width;
    screen_height = bi->height;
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
    // C'est le noyau qui parle, peut-être pour annoncer un plantage : son message doit
    // se lire, même si un programme a laissé la console au milieu d'une séquence, dans
    // une zone réduite ou en morceaux de cadre
    k->state = TEXT;
    k->remaining = 0;
    k->top = k->bottom = 0;
    k->insert = k->no_wrap = 0;
    k->frames[0] = k->frames[1] = k->shifted = 0;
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

// Une case vide, avec le fond actuel, comme les autres terminaux
static struct cell empty_cell(const struct console *k)
{
    return (struct cell){ blank.glyph, (uint8_t)(WHITE | k->paper << 4), 0 };
}

static void erase(struct console *k, uint32_t l, uint32_t from, uint32_t to)
{
    struct cell empty = empty_cell(k);
    for (uint32_t c = from; c < to; c++)
        k->cells[l * columns + c] = empty;
    mark(k, l, l);
}

// Déplace des cases qui peuvent se chevaucher : on commence par le bout qui ne sera
// pas écrasé
static void move_cells(struct cell *to, const struct cell *from, uint32_t count)
{
    if (to < from)
        for (uint32_t i = 0; i < count; i++)
            to[i] = from[i];
    else
        for (uint32_t i = count; i-- > 0;)
            to[i] = from[i];
}

// La zone qui défile : tout l'écran, sauf si un programme l'a réduite (ESC [ haut ; bas r).
// vim garde ainsi sa ligne d'état en bas pendant que le texte défile au-dessus.
static void region(const struct console *k, uint32_t *top, uint32_t *bottom)
{
    *bottom = k->bottom > 0 && k->bottom <= rows ? k->bottom : rows;
    *top = k->top < *bottom ? k->top : 0;
}

// Les lignes first à last - 1 montent de n : celles du haut disparaissent, et n lignes
// vides arrivent en bas
static void scroll_up(struct console *k, uint32_t first, uint32_t last, uint32_t n,
                      struct cell empty)
{
    if (first >= last)
        return;
    if (n > last - first)
        n = last - first;
    move_cells(k->cells + first * columns, k->cells + (first + n) * columns,
               (last - first - n) * columns);
    for (uint32_t i = (last - n) * columns; i < last * columns; i++)
        k->cells[i] = empty;
    mark(k, first, last - 1);
}

// L'inverse : elles descendent, et les lignes vides arrivent en haut
static void scroll_down(struct console *k, uint32_t first, uint32_t last, uint32_t n,
                        struct cell empty)
{
    if (first >= last)
        return;
    if (n > last - first)
        n = last - first;
    move_cells(k->cells + (first + n) * columns, k->cells + first * columns,
               (last - first - n) * columns);
    for (uint32_t i = first * columns; i < (first + n) * columns; i++)
        k->cells[i] = empty;
    mark(k, first, last - 1);
}

// Descendre d'une ligne, sans changer de colonne. Sur la dernière ligne de la zone,
// c'est la zone qui défile. Plus bas qu'elle, on s'arrête au bord de l'écran.
static void line_feed(struct console *k, struct cell empty)
{
    uint32_t top, bottom;
    region(k, &top, &bottom);
    if (k->row + 1 == bottom)
        scroll_up(k, top, bottom, 1, empty);
    else if (k->row + 1 < rows)
        k->row++;
}

// Monter d'une ligne ; sur la première de la zone, elle défile vers le bas
static void reverse_line_feed(struct console *k)
{
    uint32_t top, bottom;
    region(k, &top, &bottom);
    if (k->row == top)
        scroll_down(k, top, bottom, 1, empty_cell(k));
    else if (k->row > 0)
        k->row--;
}

// \n : pour les programmes de denyx, c'est aussi le retour en début de ligne
static void newline(struct console *k)
{
    k->col = 0;
    line_feed(k, blank);
}

// Le jeu de caractères « cadres » des terminaux VT100 : après ESC ( 0, les lettres de
// « ` » à « ~ » dessinent des coins et des traits. « lqqk » donne ┌──┐. Les programmes
// qui dessinent des cadres avec un terminal xterm s'en servent encore.
static const uint16_t frame_characters[] = {
    0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0, 0x00B1, 0x2424, 0x240B,     // ` a-i
    0x2518, 0x2510, 0x250C, 0x2514, 0x253C, 0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD,     // j-s
    0x251C, 0x2524, 0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,  // t-~
};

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
    case '\t': {                        // à la prochaine colonne multiple de 8, sans rien effacer
        uint32_t here = k->col < columns ? k->col : columns - 1;
        k->col = (here | 7) + 1 < columns ? (here | 7) + 1 : columns - 1;
        return;
    }
    case 11: case 12:                   // deux vieilles façons de passer à la ligne
        newline(k);
        return;
    case 14: case 15:                   // passer au jeu de caractères G1, revenir à G0
        k->shifted = unicode == 14;
        return;
    }
    if (unicode < ' ' || unicode == 127)        // la sonnerie et les autres : rien à montrer
        return;
    // On ne passe à la ligne qu'au caractère suivant : une ligne pleine suivie
    // de \n ne laisse pas de ligne vide
    if (k->col == columns) {
        if (k->no_wrap)
            k->col = columns - 1;
        else
            newline(k);
    }
    k->last = unicode;
    if (k->frames[k->shifted] && unicode >= '_' && unicode <= '~')
        unicode = unicode == '_' ? ' ' : frame_characters[unicode - '`'];
    struct cell *line = k->cells + k->row * columns;
    if (k->insert)
        move_cells(line + k->col + 1, line + k->col, columns - 1 - k->col);
    line[k->col++] = new_cell(k, font_glyph(unicode));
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

// ── La capture d'écran ──

void console_screen_size(uint32_t *width, uint32_t *height)
{
    *width = screen ? screen_width : 0;
    *height = screen ? screen_height : 0;
}

int console_capture(int console, uint32_t *pixels)
{
    struct console *k = &consoles[console];
    if (!screen || !k->cells)
        return ERROR_NO_DEVICE;
    // Les cases ne vont pas toujours jusqu'aux bords : ce qui reste est noir, comme
    // console_init l'a laissé à l'écran
    uint64_t count = (uint64_t)screen_width * screen_height;
    memset(pixels, 0, count * 4);

    uint32_t line_pitch = screen_width * 4;
    uint32_t cursor_col = k->col < columns ? k->col : columns - 1;
    for (uint32_t l = 0; l < rows; l++) {
        uint8_t *line = (uint8_t *)pixels + (uint64_t)l * GLYPH_H * scale * line_pitch;
        draw_cells_at(k->cells + l * columns, columns, line, line_pitch);
        // Le curseur n'est pas dans les cases : console_draw l'ajoute, nous aussi
        if (k->cursor_wanted && l == k->row) {
            struct cell under = k->cells[l * columns + cursor_col];
            under.style |= CURSOR;
            draw_cells_at(&under, 1, line + cursor_col * GLYPH_W * scale * 4, line_pitch);
        }
    }
    // Les couleurs sont dans l'ordre de l'écran : remettre le rouge en premier
    for (uint64_t p = 0; swap_red_blue && p < count; p++)
        pixels[p] = (pixels[p] & 0xFF) << 16 | (pixels[p] & 0xFF00) | (pixels[p] >> 16 & 0xFF);
    return 0;
}

// ── Les séquences ──
// Celle de nos 16 couleurs qui ressemble le plus à ce mélange de rouge, vert et bleu
static uint8_t nearest_color(uint32_t r, uint32_t g, uint32_t b)
{
    uint8_t best = 0;
    uint32_t best_distance = UINT32_MAX;
    for (uint8_t i = 0; i < 16; i++) {
        int32_t dr = (int32_t)(rgb[i] >> 16) - (int32_t)(r & 255),
                dg = (int32_t)(rgb[i] >> 8 & 255) - (int32_t)(g & 255),
                db = (int32_t)(rgb[i] & 255) - (int32_t)(b & 255);
        uint32_t distance = (uint32_t)(dr * dr + dg * dg + db * db);
        if (distance < best_distance) {
            best = i;
            best_distance = distance;
        }
    }
    return best;
}

// Les 256 couleurs des terminaux : nos 16, puis un cube de 6 × 6 × 6 mélanges, puis 24 gris
static uint8_t color_of_256(uint32_t n)
{
    static const uint8_t levels[6] = { 0, 95, 135, 175, 215, 255 };
    if (n < 16)
        return (uint8_t)n;
    if (n < 232)
        return nearest_color(levels[(n - 16) / 36], levels[(n - 16) / 6 % 6], levels[(n - 16) % 6]);
    if (n < 256)
        return nearest_color(8 + (n - 232) * 10, 8 + (n - 232) * 10, 8 + (n - 232) * 10);
    return WHITE;
}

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
        else if (n == 38 || n == 48) {
            // 38;5;n : une couleur parmi 256. 38;2;r;v;b : n'importe laquelle. Nous
            // n'en avons que 16 : on prend la plus proche.
            uint8_t color = n == 38 ? k->text : k->paper;
            if (i + 2 <= k->index && k->numbers[i + 1] == 5) {
                color = color_of_256(k->numbers[i + 2]);
                i += 2;
            } else if (i + 4 <= k->index && k->numbers[i + 1] == 2) {
                color = nearest_color(k->numbers[i + 2], k->numbers[i + 3], k->numbers[i + 4]);
                i += 4;
            } else
                i = k->index;           // incomplète : ne pas prendre la suite pour autre chose
            if (n == 38)
                k->text = color;
            else
                k->paper = color;
        }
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

// ESC 7 et ESC 8 : retenir où on en est, allure du texte comprise, puis y revenir
static void save_cursor(struct console *k)
{
    k->saved_col = k->col;
    k->saved_row = k->row;
    k->saved_text = k->text;
    k->saved_paper = k->paper;
    k->saved_style = k->style;
    k->saved_reversed = k->reversed;
    k->saved_frames[0] = k->frames[0];
    k->saved_frames[1] = k->frames[1];
    k->saved_shifted = k->shifted;
}

static void restore_cursor(struct console *k)
{
    k->col = k->saved_col;
    k->row = k->saved_row < rows ? k->saved_row : rows - 1;
    k->text = k->saved_text;
    k->paper = k->saved_paper;
    k->style = k->saved_style;
    k->reversed = k->saved_reversed;
    k->frames[0] = k->saved_frames[0];
    k->frames[1] = k->saved_frames[1];
    k->shifted = k->saved_shifted;
}

// Défaire les réglages d'un programme en plein écran, sans toucher à ce qui est
// affiché ni à la position : ESC [ ! p. Un programme qui s'arrête mal en laisse derrière
// lui, et le suivant écrirait dans une zone réduite, ou en morceaux de cadre.
static void reset_modes(struct console *k)
{
    k->top = k->bottom = 0;
    k->insert = k->no_wrap = 0;
    k->frames[0] = k->frames[1] = k->shifted = 0;
    k->cursor_wanted = 1;
    reset(k);
    save_cursor(k);
}

// ESC [ ? nombres h ou l : des réglages propres aux terminaux VT et xterm. Ceux qui
// n'ont pas de sens ici (la souris, le clignotement...) sont lus et laissés de côté.
static void set_private_modes(struct console *k, int on)
{
    for (int i = 0; i <= k->index; i++)
        switch (k->numbers[i]) {
        case 7: k->no_wrap = !on; break;
        case 25: k->cursor_wanted = on; break;
        case 47: case 1047: case 1049: use_second_screen(k, on); break;
        case 1048:
            if (on)
                save_cursor(k);
            else
                restore_cursor(k);
            break;
        }
}

static void run_sequence(struct console *k, char letter)
{
    uint32_t first = k->numbers[0], n = first ? first : 1;
    uint32_t here = k->col < columns ? k->col : columns - 1;
    uint32_t top, bottom;
    region(k, &top, &bottom);
    struct cell *line = k->cells + k->row * columns;
    if (k->private == '?' && !k->between && (letter == 'h' || letter == 'l')) {
        set_private_modes(k, letter == 'h');
        return;
    }
    if (k->between == '!' && letter == 'p' && !k->private) {
        reset_modes(k);
        return;
    }
    // Le reste des séquences marquées (« ESC [ > c », « ESC [ ? 1 $ p », « ESC [ 2 SP q »)
    // pose des questions ou règle des détails d'un vrai xterm : rien à faire ici
    if (k->private || k->between)
        return;
    switch (letter) {
    // Monter et descendre s'arrêtent aux bords de la zone qui défile, quand on y est
    case 'A': {
        uint32_t stop = k->row >= top ? top : 0;
        k->row = k->row - stop > n ? k->row - n : stop;
        break;
    }
    case 'B': case 'e': {
        uint32_t stop = k->row < bottom ? bottom - 1 : rows - 1;
        k->row = stop - k->row > n ? k->row + n : stop;
        break;
    }
    case 'C': case 'a': k->col = n < columns - 1 - here ? here + n : columns - 1; break;
    case 'D': k->col = here - (n < here ? n : here); break;
    case 'E': case 'F': {               // n lignes plus bas ou plus haut, en début de ligne
        uint32_t stop = letter == 'E' ? (k->row < bottom ? bottom - 1 : rows - 1)
                                      : (k->row >= top ? top : 0);
        if (letter == 'E')
            k->row = stop - k->row > n ? k->row + n : stop;
        else
            k->row = k->row - stop > n ? k->row - n : stop;
        k->col = 0;
        break;
    }
    case 'G': case '`': k->col = limit(n, columns); break;
    case 'd': k->row = limit(n, rows); break;
    case 'I':                           // n tabulations en avant, ou en arrière (Z)
        for (; n && here < columns - 1; n--)
            here = (here | 7) + 1 < columns ? (here | 7) + 1 : columns - 1;
        k->col = here;
        break;
    case 'Z':
        for (; n && here > 0; n--)
            here = (here - 1) & ~7u;
        k->col = here;
        break;
    case '@':                           // n cases vides ici : la fin de la ligne recule
        if (n > columns - here)
            n = columns - here;
        move_cells(line + here + n, line + here, columns - here - n);
        erase(k, k->row, here, here + n);
        break;
    case 'P':                           // n cases supprimées : la fin de la ligne avance
        if (n > columns - here)
            n = columns - here;
        move_cells(line + here, line + here + n, columns - here - n);
        erase(k, k->row, columns - n, columns);
        break;
    case 'X':                           // n cases effacées, sans rien déplacer
        erase(k, k->row, here, n < columns - here ? here + n : columns);
        break;
    case 'L': case 'M':                 // n lignes insérées ici, ou supprimées (M) : le
        if (k->row >= top && k->row < bottom) {     // bas de la zone descend ou remonte
            if (letter == 'L')
                scroll_down(k, k->row, bottom, n, empty_cell(k));
            else
                scroll_up(k, k->row, bottom, n, empty_cell(k));
            k->col = 0;
        }
        break;
    case 'S': scroll_up(k, top, bottom, n, empty_cell(k)); break;       // la zone défile de n lignes
    case 'T': scroll_down(k, top, bottom, n, empty_cell(k)); break;
    case 'b':                           // le dernier caractère, encore n fois
        if (k->last >= ' ')
            for (uint32_t c = k->last; n; n--)
                put_char(k, c);
        break;
    case 'h': case 'l':                 // 4 : écrire en insérant, ou en remplaçant
        for (int i = 0; i <= k->index; i++)
            if (k->numbers[i] == 4)
                k->insert = letter == 'h';
        break;
    case 'r': {                         // haut ; bas : la zone qui défile ; sans nombre, tout l'écran
        uint32_t last = k->index && k->numbers[1] && k->numbers[1] < rows ? k->numbers[1] : rows;
        if (n < last) {                 // au moins deux lignes
            k->top = n - 1;
            k->bottom = last;
        } else
            k->top = k->bottom = 0;
        k->col = k->row = 0;
        break;
    }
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
        k->row = k->saved_row < rows ? k->saved_row : rows - 1;
        break;
    case 'm': set_style(k); break;
    }
}

// Ce qui suit ESC quand ce n'est pas « [ »
static void run_escape(struct console *k, char byte)
{
    switch (byte) {
    case '[':
        k->state = NUMBERS;
        k->index = 0;
        k->private = k->between = 0;
        k->numbers[0] = 0;
        break;
    // Un texte qui n'est pas pour l'écran : « ESC ] 0 ; titre » pour le titre de la
    // fenêtre, que bash envoie à chaque invite sur bien des serveurs. À lire jusqu'au bout.
    case ']': case 'P': case '^': case '_': case 'X':
        k->state = STRING;
        k->string_length = 0;
        break;
    case '(': case ')':                 // le choix du jeu G0 ou G1 : un octet suit
        k->state = CHARSET;
        k->index = byte == ')';
        break;
    case '*': case '+': case '-': case '.': case '/': case '#': case '%': case ' ':
        k->state = CHARSET;             // d'autres choix sans effet ici : un octet suit aussi
        k->index = 2;
        break;
    case '7': save_cursor(k); break;
    case '8': restore_cursor(k); break;
    case 'D': line_feed(k, empty_cell(k)); break;           // descendre d'une ligne
    case 'E':                                               // et revenir au début
        k->col = 0;
        line_feed(k, empty_cell(k));
        break;
    case 'M': reverse_line_feed(k); break;                  // monter d'une ligne
    case 'c':                           // tout remettre à neuf
        use_second_screen(k, 0);
        reset_modes(k);
        clear(k->cells);
        k->col = k->row = 0;
        mark(k, 0, rows - 1);
        break;
    case 27:                            // encore ESC : on recommence
        k->state = ESCAPE;
        break;
    }
}

// Un texte qui n'est pas pour l'écran ne dépasse jamais cette longueur. Sans limite, un
// ESC ] venu d'un fichier affiché par erreur avalerait tout ce qui suit, pour toujours.
#define STRING_MAX 4096

// Renvoie 1 si cet octet fait partie d'une séquence
static int read_sequence(struct console *k, char byte)
{
    uint8_t o = (uint8_t)byte;
    switch (k->state) {
    case TEXT:
        if (o != 27)
            return 0;
        k->state = ESCAPE;
        return 1;
    case ESCAPE:
        k->state = TEXT;
        run_escape(k, byte);
        return 1;
    case CHARSET:
        if (k->index < 2)
            k->frames[k->index] = o == '0';     // « 0 » : les cadres ; « B » et les autres : normal
        k->state = TEXT;
        return 1;
    case STRING:                        // fini par la sonnerie (7) ou par « ESC \ »
        if (o == 7 || o == 0x18 || o == 0x1A || ++k->string_length > STRING_MAX)
            k->state = TEXT;
        else if (o == 27)
            k->state = STRING_ESCAPE;
        return 1;
    case STRING_ESCAPE:
        k->state = TEXT;
        if (o != '\\')
            run_escape(k, byte);        // ce n'était pas la fin : une nouvelle séquence
        return 1;
    case NUMBERS: case IGNORED:
        break;
    }
    // Après « ESC [ » : des nombres séparés par « ; », puis une lettre qui dit quoi faire
    if (o == 27)
        k->state = ESCAPE;
    else if (o == 0x18 || o == 0x1A)    // abandon
        k->state = TEXT;
    else if (o < ' ')
        return 0;                       // un retour à la ligne au milieu : il compte quand même
    else if (o >= '0' && o <= '9') {
        if (k->numbers[k->index] < 10000)
            k->numbers[k->index] = k->numbers[k->index] * 10 + (uint32_t)(o - '0');
    } else if (o == ';' || o == ':') {
        if (k->index + 1 < MAX_NUMBERS)
            k->numbers[++k->index] = 0;
        else
            k->state = IGNORED;         // trop longue : la lire sans la suivre
    } else if (o >= '<' && o <= '?')
        k->private = byte;
    else if (o < '0')
        k->between = byte;
    else if (o >= '@' && o <= '~') {    // une lettre la termine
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
