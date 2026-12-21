// less : lit un fichier, ou ce que donne une commande (ls /bin | less), page par page
//
// Le texte n'est lu qu'au fur et à mesure. Une ligne trop longue occupe plusieurs
// rangées de l'écran : « rows » dit où commence chacune.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/screen.h>
#include <denyx/system.h>
#include <denyx/text.h>

struct row {
    size_t start;                       // dans text
    long line;                          // numéro de la ligne, à partir de 0
};

static const char *name;
static int fd, finished, failure;        // failure : un numéro d'errno
static char *text;                      // un 0 termine chaque ligne
static size_t filled, room, divided;    // lu, possible, déjà découpé en rangées
static struct row *rows;
static size_t row_count, row_room;
static int column;                      // où en est la dernière rangée
static size_t top;                      // la première rangée montrée
static char wanted[200];                // ce qu'on cherche
static struct pattern pattern = { .text = wanted };

static void *grow(void *old, size_t used, size_t size)
{
    void *new = malloc(size);
    if (!new)
        return 0;
    if (used)
        memcpy(new, old, used);
    free(old);
    return new;
}

static void add_row(size_t start, long line)
{
    if (row_count == row_room) {
        struct row *more = grow(rows, row_count * sizeof(*rows), (2 * row_room + 256) * sizeof(*rows));
        if (!more) {
            finished = 1;
            failure = ENOMEM;
            return;
        }
        rows = more;
        row_room = 2 * row_room + 256;
    }
    rows[row_count++] = (struct row){ start, line };
    column = 0;
}

static void divide(void)
{
    while (divided < filled) {
        const char *s = text + divided, *after = s;
        uint8_t first = (uint8_t)*s;
        size_t size = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
        if (divided + size > filled && !finished)
            return;                     // un caractère dont il manque la fin
        if (!*s) {
            divided++;
            if (divided < filled || !finished)
                add_row(divided, rows[row_count - 1].line + 1);
            continue;
        }
        uint32_t c = next_character(&after);
        int cells = character_cells(c, column);
        if (column + cells > screen_columns && column)
            add_row(divided, rows[row_count - 1].line);
        column += character_cells(c, column);
        divided = (size_t)(after - text);
    }
}

static void load_more(void)
{
    static char buffer[32768];
    ssize_t n = read(fd, buffer, sizeof(buffer));
    int error = n < 0 ? errno : 0;
    if (filled + 2 * sizeof(buffer) > room && n > 0) {
        char *more = grow(text, filled, 2 * room + 4 * sizeof(buffer));
        if (!more) {
            n = -1;
            error = ENOMEM;
        }
        else {
            text = more;
            room = 2 * room + 4 * sizeof(buffer);
        }
    }
    if (n <= 0) {
        finished = 1;
        failure = error;
    }
    for (ssize_t i = 0; i < n; i++)
        if (buffer[i])
            text[filled++] = buffer[i] == '\n' ? 0 : buffer[i];
        else {                          // un vrai 0, écrit autrement, se verra : ^@
            text[filled++] = (char)0xC0;
            text[filled++] = (char)0x80;
        }
    if (text)
        text[filled] = 0;
    divide();
    // La dernière ligne finit par \n : il n'y en a pas une autre, vide, après elle
    if (finished && row_count > 1 && rows[row_count - 1].start == filled)
        row_count--;
}

static void load_rows(size_t count)
{
    while (!finished && row_count < count)
        load_more();
}

static size_t height(void)
{
    return (size_t)screen_rows - 1;
}

static void go(size_t row)
{
    load_rows(row + height() + 1);
    size_t last = row_count > height() ? row_count - height() : 0;
    top = row < last ? row : last;
}

static const char *line_start(size_t row)
{
    while (row > 0 && rows[row - 1].line == rows[row].line)
        row--;
    return text + rows[row].start;
}

// ── Afficher ──
static void show_row(size_t r)
{
    const char *s = text + rows[r].start;
    const char *end = r + 1 < row_count ? text + rows[r + 1].start : text + filled;
    if (end > s && !end[-1])
        end--;
    // Ce qu'on cherche est en inverse, même à cheval sur deux rangées
    const char *line = line_start(r), *from = line, *a, *b;
    while (*wanted && s < end && find_pattern(&pattern, line, from, &a, &b) && a < end) {
        from = b;
        if (b == a) {                   // x* peut ne rien contenir
            if (!*from)
                break;
            next_character(&from);
            continue;
        }
        if (b <= s)
            continue;
        a = a > s ? a : s;
        b = b < end ? b : end;
        screen_text(s, (size_t)(a - s));
        screen_style(STYLE_BAR);
        screen_text(a, (size_t)(b - a));
        screen_style(STYLE_NORMAL);
        s = b;
    }
    screen_text(s, (size_t)(end - s));
}

static void show(const char *message)
{
    size_t r = top;
    for (size_t i = 0; i < height(); i++, r++) {
        screen_row((int)i);
        if (r < row_count && filled)
            show_row(r);
        else {
            screen_style(STYLE_GRAY);
            screen_print("~");
        }
    }
    r = r < row_count ? r : row_count;
    screen_row(screen_rows - 1);
    screen_style(STYLE_BAR);
    screen_print(" %s   ", name);
    if (failure)
        screen_print("%s   ", strerror(failure));
    if (message)
        screen_print("%s   ", message);
    else if (filled)
        screen_print("line %ld to %ld%s   ", rows[top].line + 1, rows[r - 1].line + 1,
                     finished && r == row_count ? ", the end" : "");
    screen_print("q quit   arrows, space, b: move   g first   G last   / search   n next   N previous");
    screen_fill();
    screen_show(-1, 0);
}

// ── Chercher ──
static size_t row_of(const char *place)
{
    size_t low = 0, high = row_count, at = (size_t)(place - text);
    while (high - low > 1) {
        size_t middle = (low + high) / 2;
        if (rows[middle].start <= at)
            low = middle;
        else
            high = middle;
    }
    return low;
}

static const char *search_down(void)
{
    const char *a, *b;
    while (!finished)
        load_more();
    if (!filled || top + 1 >= row_count)
        return "not found after this page";
    const char *line = line_start(top + 1), *from = text + rows[top + 1].start;
    while (line < text + filled) {
        if (find_pattern(&pattern, line, from, &a, &b)) {
            top = row_of(a);            // en haut de l'écran, même près de la fin
            return 0;
        }
        line += strlen(line) + 1;
        from = line;
    }
    return "not found after this page";
}

static const char *search_up(void)
{
    const char *limit = text + rows[top].start, *a, *b;
    for (size_t r = top; filled;) {
        const char *line = line_start(r), *found = 0, *from = line;
        while (from < limit && find_pattern(&pattern, line, from, &a, &b) && a < limit) {
            found = a;
            from = a;
            if (!*from)
                break;
            next_character(&from);
        }
        if (found) {
            top = row_of(found);
            return 0;
        }
        if (line == text)
            break;
        limit = line;
        r = row_of(line - 1);
    }
    return "not found before this page";
}

static const char *ask(void)
{
    char answer[sizeof(wanted)];
    if (!screen_ask("Search:", answer, sizeof(answer)))
        return 0;
    if (*answer)                        // sans réponse : la même chose encore
        memcpy(wanted, answer, sizeof(wanted));
    pattern.ignore_case = !has_capital(wanted);
    if (!*wanted)
        return 0;
    // Il est peut-être déjà sur la première rangée
    const char *a, *b, *line = filled ? line_start(top) : "";
    if (find_pattern(&pattern, line, filled ? text + rows[top].start : line, &a, &b)
        && row_of(a) == top)
        return 0;
    return search_down();
}

static int copy(void)                   // less | wc : il n'y a pas d'écran à remplir
{
    static char buffer[32768];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        write_all(1, buffer, (size_t)n);
    return n < 0 ? complain("less", name, errno) : 0;
}

int main(int argc, char **argv)
{
    int columns, lines;
    if (argc > 2 || (argc == 2 && argv[1][0] == '-' && argv[1][1])
        || (argc == 1 && console_size(0, &columns, &lines) == 0)) {
        fprintf(stderr, "usage: less FILE   or   COMMAND | less\n");
        return 2;
    }
    name = argc == 2 && strcmp(argv[1], "-") ? argv[1] : "(input)";
    fd = *name == '(' && (argc == 1 || argv[1][0] == '-') ? 0 : open(name, O_RDONLY);
    if (fd < 0)
        return complain("less", name, errno);
    struct stat info;
    if (fstat(fd, &info) == 0 && S_ISDIR(info.st_mode))
        return complain("less", name, EISDIR);
    if (screen_open() < 0)
        return copy();
    add_row(0, 0);
    go(0);
    const char *message = 0;
    for (;;) {
        show(message);
        message = 0;
        int key = screen_key(0);
        switch (key) {
        case 'q': case 'Q':
            screen_close();
            return 0;
        case KEY_DOWN: case '\n': case 'j':
            go(top + 1);
            break;
        case KEY_UP: case 'k':
            top -= top > 0;
            break;
        case KEY_PAGE_DOWN: case ' ': case 'f':
            go(top + height());
            break;
        case KEY_PAGE_UP: case 'b':
            top -= top < height() ? top : height();
            break;
        case KEY_HOME: case 'g':
            top = 0;
            break;
        case KEY_END: case 'G':
            while (!finished)
                load_more();
            go(row_count);
            break;
        case '/':
            message = ask();
            break;
        case 'n':
            message = *wanted ? search_down() : ask();
            break;
        case 'N':
            message = *wanted ? search_up() : ask();
            break;
        default:
            if (key < 0) {
                screen_close();
                return 1;
            }
        }
    }
}
