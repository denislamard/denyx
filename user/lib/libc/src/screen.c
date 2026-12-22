// libc/src/screen.c : les programmes qui occupent tout l'écran
//
// Les séquences envoyées sont décrites dans kernel/console/console.h.
#include "libc.h"
#include <signal.h>
#include <denyx/screen.h>

struct row {
    char *now, *before;                 // ce qu'on compose, ce qui est affiché
    size_t length, room, length_before;
    int cells, skipped;                 // sa largeur, et ce qui dépasse à gauche
};

int screen_columns, screen_rows;
static struct row *rows, *row;
static int cursor_row = -1, cursor_column;

static void add(const char *s, size_t n)
{
    if (row->length + n > row->room) {
        size_t room = 2 * (row->length + n) + 64;
        char *bigger = malloc(room);
        if (!bigger)                    // la ligne sera incomplète
            return;
        if (row->length)
            memcpy(bigger, row->now, row->length);
        free(row->now);
        row->now = bigger;
        row->room = room;
    }
    memcpy(row->now + row->length, s, n);
    row->length += n;
}

void screen_row(int number)
{
    row = &rows[number];
    row->length = 0;
    row->cells = 0;
    row->skipped = 0;
}

void screen_skip(int cells)
{
    row->skipped = cells;
}

void screen_style(const char *style)
{
    add(style, strlen(style));
}

static void put_cell(const char *bytes, size_t n)
{
    if (row->cells >= row->skipped && row->cells - row->skipped < screen_columns)
        add(bytes, n);
    row->cells++;
}

int character_cells(uint32_t c, int column)
{
    return c == '\t' ? 8 - column % 8 : c < ' ' || c == 127 ? 2 : 1;
}

void screen_text(const char *s, size_t length)
{
    for (const char *end = s + length; s < end;) {
        uint32_t c = next_character(&s);
        char bytes[4];
        if (c == '\t')
            for (int n = character_cells(c, row->cells); n > 0; n--)
                put_cell(" ", 1);
        else if (c < ' ' || c == 127) {
            bytes[0] = (char)(c ^ 64);          // Ctrl+A vaut 1 : ^A
            put_cell("^", 1);
            put_cell(bytes, 1);
        } else
            put_cell(bytes, put_character(c, bytes));
    }
}

void screen_fill(void)
{
    while (row->cells - row->skipped < screen_columns)
        put_cell(" ", 1);
}

// ── Afficher ──

// Suspendus, puis relancés en arrière-plan (bg), on n'a plus le droit de dessiner :
// attendre d'y être invité, comme le noyau le fait pour lire le clavier
static void wait_our_turn(void)
{
    if (tcgetpgrp(1) != getpgrp())
        raise(SIGTTIN);
}

int screen_open(void)
{
    if (console_size(1, &screen_columns, &screen_rows) < 0)
        return -1;
    rows = calloc((size_t)screen_rows, sizeof(*rows));
    if (!rows)
        return -1;
    row = rows;
    wait_our_turn();
    return 0;
}

void screen_close(void)
{
    printf("\033[0m\033[?1049l");
    fflush(stdout);
}

static void send(const char *s, size_t n)
{
    static char buffer[4096];           // un seul envoi pour plusieurs petites lignes
    static size_t filled;
    if (filled + n > sizeof(buffer) || !s) {
        fflush(stdout);                 // ce que printf garde passe d'abord
        write_all(1, buffer, filled);
        filled = 0;
    }
    if (n > sizeof(buffer))
        write_all(1, s, n);
    else if (s) {
        memcpy(buffer + filled, s, n);
        filled += n;
    }
}

static void send_text(const char *s)
{
    send(s, strlen(s));
}

void screen_show(int at_row, int at_column)
{
    char place[32];
    cursor_row = at_row;
    cursor_column = at_column;
    wait_our_turn();
    send_text("\033[?1049h\033[?25l");
    for (int i = 0; i < screen_rows; i++) {
        struct row *r = &rows[i];
        if (r->before && r->length == r->length_before
            && memcmp(r->now, r->before, r->length) == 0)
            continue;
        snprintf(place, sizeof(place), "\033[%d;1H", i + 1);
        send_text(place);
        send(r->now ? r->now : "", r->length);
        // Une ligne pleine n'a pas de fin à effacer
        send_text(r->cells - r->skipped < screen_columns ? "\033[0m\033[K" : "\033[0m");
        free(r->before);
        r->before = malloc(r->length + 1);      // sans mémoire, on la renverra
        r->length_before = r->length;
        if (r->before && r->length)
            memcpy(r->before, r->now, r->length);
    }
    if (at_row >= 0) {
        snprintf(place, sizeof(place), "\033[%d;%dH\033[?25h", at_row + 1, at_column + 1);
        send_text(place);
    }
    send(0, 0);
}

int screen_key(long ms)
{
    for (;;) {
        int key = read_key_ms(ms);
        if (key != KEY_RESUMED)
            return key;
        for (int i = 0; i < screen_rows; i++) {     // l'écran a servi à d'autres
            free(rows[i].before);
            rows[i].before = 0;
        }
        screen_show(cursor_row, cursor_column);
    }
}

// Un texte aussi long que nécessaire, mais une ligne de l'écran suffit
void screen_print(const char *format, ...)
{
    char text[1024];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    screen_text(text, (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1);
}

int screen_ask(const char *question, char *answer, size_t size)
{
    size_t length = 0;
    for (;;) {
        char bytes[4];
        answer[length] = 0;
        screen_row(screen_rows - 1);
        screen_style(STYLE_YELLOW);
        screen_print("%s ", question);
        screen_style(STYLE_NORMAL);
        screen_print("%s", answer);
        screen_show(screen_rows - 1, row->cells < screen_columns ? row->cells : screen_columns - 1);
        int key = screen_key(0);
        if (key == '\n')
            return 1;
        if (key < 0 || key == KEY_ESCAPE || key == 3)
            return 0;
        if (key == '\b')
            while (length > 0 && (answer[--length] & 0xC0) == 0x80)
                ;
        else if (key >= ' ' && key < KEY_UP) {
            size_t n = put_character((uint32_t)key, bytes);
            if (length + n < size) {
                memcpy(answer + length, bytes, n);
                length += n;
            }
        }
    }
}
