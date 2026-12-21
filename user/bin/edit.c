// edit : modifie un fichier texte
//
// Tout le fichier est en mémoire, d'un seul tenant, avec ses \n. Une seule fonction le
// modifie, change() : elle note ce qu'elle fait, ce qui permet d'annuler et de refaire.
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <denyx/screen.h>
#include <denyx/system.h>
#include <denyx/text.h>

enum { CTRL_C = 3, CTRL_F = 6, CTRL_G = 7, CTRL_N = 14, CTRL_Q = 17, CTRL_S = 19,
       CTRL_V = 22, CTRL_X = 24, CTRL_Y = 25, CTRL_Z = 26 };

static char path[PATH_MAX];
static char *text;                      // un 0 de plus à la fin
static size_t length, room;
static size_t cursor;                   // en octets
static int goal = -1;                   // la colonne à retrouver en montant ou descendant
static long top;                        // numéro de la première ligne montrée
static int left;                        // ce qui dépasse à gauche, en cases
static char message[200];               // montré jusqu'à la touche suivante

static char *copied;                    // par Ctrl+C ou Ctrl+X
static size_t copied_length;
static int cutting;                     // des Ctrl+X qui se suivent s'ajoutent

// ── L'historique des changements ──
struct change {
    size_t at, removed, added;
    char *bytes;                        // ce qui a été enlevé, puis ce qui a été ajouté
    size_t cursor;                      // où il était avant
};
static struct change *changes;
static size_t change_count, change_room, done;  // done : combien sont appliqués
static size_t saved;                            // valeur de done à l'enregistrement
static int typing;                              // la lettre suivante prolonge le dernier
#define NEVER ((size_t)-1)

static int out_of_memory(void)
{
    snprintf(message, sizeof(message), "Not enough memory: nothing was changed");
    return 0;
}

// Les octets eux-mêmes, sans rien noter
static int replace(size_t at, size_t removed, const char *bytes, size_t added)
{
    if (length - removed + added + 1 > room) {
        size_t size = 2 * (length + added) + 4096;
        char *bigger = malloc(size);
        if (!bigger)
            return out_of_memory();
        if (length)
            memcpy(bigger, text, length);
        free(text);
        text = bigger;
        room = size;
    }
    memmove(text + at + added, text + at + removed, length - at - removed);
    if (added)
        memcpy(text + at, bytes, added);
    length += added - removed;
    text[length] = 0;
    return 1;
}

static int change(size_t at, size_t removed, const char *bytes, size_t added)
{
    if (!removed && !added)
        return 1;
    // Des lettres tapées à la suite s'annulent ensemble, mot par mot
    struct change *last = done ? &changes[done - 1] : 0;
    int joins = typing && last && !removed && !last->removed && done == change_count
                && done != saved && last->at + last->added == at && *bytes != '\n'
                && !(*bytes != ' ' && last->bytes[last->added - 1] == ' ');
    size_t old = joins ? last->added : 0;
    char *kept = malloc(old + removed + added);
    if (!kept)
        return out_of_memory();
    if (!joins && done == change_room) {
        size_t size = 2 * change_room + 64;
        struct change *more = malloc(size * sizeof(*more));
        if (!more) {
            free(kept);
            return out_of_memory();
        }
        if (change_count)
            memcpy(more, changes, change_count * sizeof(*more));
        free(changes);
        changes = more;
        change_room = size;
    }
    if (old)
        memcpy(kept, last->bytes, old);
    if (removed)
        memcpy(kept, text + at, removed);
    if (added)
        memcpy(kept + old + removed, bytes, added);
    if (!replace(at, removed, bytes, added)) {
        free(kept);
        return 0;
    }
    if (joins) {
        free(last->bytes);
        last->bytes = kept;
        last->added += added;
    } else {
        // Ce qui avait été annulé ne peut plus être refait
        while (change_count > done)
            free(changes[--change_count].bytes);
        if (saved != NEVER && saved > done)
            saved = NEVER;
        changes[done++] = (struct change){ at, removed, added, kept, cursor };
        change_count = done;
    }
    cursor = at + added;
    return 1;
}

static void undo(void)
{
    if (!done) {
        snprintf(message, sizeof(message), "Nothing to undo");
        return;
    }
    const struct change *c = &changes[done - 1];
    if (replace(c->at, c->added, c->bytes, c->removed)) {
        cursor = c->cursor;
        done--;
    }
}

static void redo(void)
{
    if (done == change_count) {
        snprintf(message, sizeof(message), "Nothing to redo");
        return;
    }
    const struct change *c = &changes[done];
    if (replace(c->at, c->removed, c->bytes + c->removed, c->added)) {
        cursor = c->at + c->added;
        done++;
    }
}

// ── Se repérer ──
static size_t line_start(size_t at)
{
    while (at > 0 && text[at - 1] != '\n')
        at--;
    return at;
}

static size_t line_end(size_t at)
{
    while (at < length && text[at] != '\n')
        at++;
    return at;
}

static size_t after(size_t at)
{
    const char *s = text + at;
    if (at >= length)
        return length;
    next_character(&s);
    return (size_t)(s - text);
}

static size_t before(size_t at)
{
    // Reculer d'un caractère : celui dont la fin est ici. Un octet isolé compte pour un.
    for (size_t back = 4; back > 1; back--)
        if (at >= back && ((uint8_t)text[at - back] >= 0xC0) && after(at - back) == at)
            return at - back;
    return at ? at - 1 : 0;
}

static int column_of(size_t at)         // en cases, comme à l'écran
{
    int column = 0;
    const char *s = text + line_start(at);
    while (s < text + at)
        column += character_cells(next_character(&s), column);
    return column;
}

static size_t at_column(size_t start, int wanted)
{
    const char *s = text + start;
    int column = 0;
    while (s < text + length && *s != '\n') {
        const char *here = s;
        column += character_cells(next_character(&s), column);
        if (column > wanted)
            return (size_t)(here - text);
    }
    return (size_t)(s - text);
}

static long lines_before(size_t at)
{
    long n = 0;
    for (size_t i = 0; i < at; i++)
        n += text[i] == '\n';
    return n;
}

static void move_lines(long step)
{
    size_t start = line_start(cursor);
    int wanted = goal >= 0 ? goal : column_of(cursor);
    for (; step < 0 && start > 0; step++)
        start = line_start(start - 1);
    for (; step > 0 && line_end(start) < length; step--)
        start = line_end(start) + 1;
    cursor = at_column(start, wanted);
    goal = wanted;
}

// ── Afficher ──
static int height(void)
{
    return screen_rows > 2 ? screen_rows - 2 : 1;
}

static void show(void)
{
    long line = lines_before(cursor), last = line + lines_before(length) - lines_before(cursor);
    int column = column_of(cursor), tall = height();
    // Si le curseur est sorti de l'écran : le suivre, ou s'il est loin, le centrer
    if (line < top)
        top = top - line > tall / 2 ? line - tall / 2 : line;
    if (line >= top + tall)
        top = line - top - tall > tall / 2 ? line - tall / 2 : line - tall + 1;
    top = top > 0 ? top : 0;
    if (column < left || column >= left + screen_columns)
        left = column < screen_columns ? 0 : column - screen_columns / 2;

    screen_row(0);
    screen_style(STYLE_BAR);
    screen_print(" %s%s   line %ld of %ld, column %d", *path ? path : "(no name)",
                 done != saved ? " (modified)" : "", line + 1, last + 1, column + 1);
    screen_fill();
    size_t at = line_start(cursor);
    for (long i = line; i > top; i--)
        at = line_start(at - 1);
    int more = 1;
    for (int i = 1; i <= tall; i++) {
        screen_row(i);
        if (!more) {
            screen_style(STYLE_GRAY);
            screen_print("~");
            continue;
        }
        size_t end = line_end(at);
        screen_skip(left);
        screen_text(text + at, end - at);
        more = end < length;
        at = end + 1;
    }
    screen_row(screen_rows - 1);
    if (*message) {
        screen_style(STYLE_YELLOW);
        screen_print(" %s", message);
    } else {
        screen_style(STYLE_GRAY);
        screen_print(" Ctrl+  S save  Q quit  Z undo  Y redo  X cut line  C copy line  V paste"
                     "  F find  N next  G go to line");
    }
    screen_show((int)(line - top) + 1, column - left);
}

// ── Le fichier ──
// Renvoie 0, ou la raison (un numéro d'errno)
static int load(void)
{
    static char buffer[32768];
    struct stat info;
    int fd = *path ? open(path, O_RDONLY) : -1, error = *path ? errno : ENOENT;
    if (fd < 0 && error == ENOENT) {
        snprintf(message, sizeof(message), "New file");
        return replace(0, 0, "", 0) ? 0 : ENOMEM;
    }
    if (fd < 0)
        return error;
    error = 0;
    if (fstat(fd, &info) < 0)
        error = errno;
    else if (!S_ISREG(info.st_mode))                // /dev/zero n'a pas de fin
        error = S_ISDIR(info.st_mode) ? EISDIR : EINVAL;
    ssize_t n;
    while (!error && (n = read(fd, buffer, sizeof(buffer))) != 0)
        if (n < 0)
            error = errno;
        else if (!replace(length, 0, buffer, (size_t)n))
            error = ENOMEM;
    close(fd);
    return error ? error : replace(0, 0, "", 0) ? 0 : ENOMEM;
}

static int save(void)
{
    char answer[PATH_MAX];
    if (!*path) {
        if (!screen_ask("File name:", answer, sizeof(answer)) || !*answer)
            return 0;
        struct stat info;
        if (stat(answer, &info) == 0) {
            char sure[4];
            if (!screen_ask("This file exists. Replace it? y or n:", sure, sizeof(sure))
                || (sure[0] != 'y' && sure[0] != 'Y'))
                return 0;
        }
        memcpy(path, answer, sizeof(path));
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int failed = fd < 0 || write_all(fd, text, length) < 0, error = errno;
    if (fd >= 0 && close(fd) < 0 && !failed) {
        failed = 1;
        error = errno;
    }
    if (failed) {
        snprintf(message, sizeof(message), "NOT SAVED: %s", strerror(error));
        return 0;
    }
    sync();                             // qu'une coupure de courant n'enlève rien
    saved = done;
    snprintf(message, sizeof(message), "Saved, %lu bytes", length);
    return 1;
}

static int may_quit(void)
{
    char answer[4];
    if (done == saved)
        return 1;
    while (screen_ask("Save the changes? y or n (Escape: go back):", answer, sizeof(answer))) {
        if (answer[0] == 'n' || answer[0] == 'N')
            return 1;
        if (answer[0] == 'y' || answer[0] == 'Y')
            return save();
    }
    return 0;
}

// ── Chercher ──
static char wanted[200];

// Dans une ligne, à partir de `from`. Son \n devient un 0 pendant ce temps.
static int find_in_line(const struct pattern *p, size_t from)
{
    const char *a, *b;
    size_t end = line_end(from);
    char kept = text[end];
    text[end] = 0;
    int found = find_pattern(p, text + from, text + from, &a, &b);
    text[end] = kept;
    if (found)
        cursor = (size_t)(a - text);
    return found;
}

static void find_next(void)
{
    const struct pattern p = { .text = wanted, .plain = 1, .ignore_case = !has_capital(wanted) };
    size_t start = cursor;
    if (!*wanted)
        return;
    if (cursor < length && text[cursor] != '\n' && find_in_line(&p, after(cursor)))
        return;
    for (size_t at = line_end(cursor); at < length; at = line_end(at + 1))
        if (find_in_line(&p, at + 1))
            return;
    for (size_t at = 0; at <= start; at = line_end(at) + 1)
        if (find_in_line(&p, at)) {
            snprintf(message, sizeof(message), cursor == start ? "This is the only one"
                                                               : "Back to the beginning");
            return;
        }
    snprintf(message, sizeof(message), "Not found: %s", wanted);
}

static void find(void)
{
    char answer[sizeof(wanted)];
    if (!screen_ask("Find:", answer, sizeof(answer)))
        return;
    if (*answer)                        // sans réponse : la même chose encore
        memcpy(wanted, answer, sizeof(wanted));
    find_next();
}

static void go_to_line(void)
{
    char answer[16];
    long number;
    if (!screen_ask("Line number:", answer, sizeof(answer)) || !*answer)
        return;
    if (!parse_number(answer, &number) || number < 1) {
        snprintf(message, sizeof(message), "Not a line number: %s", answer);
        return;
    }
    cursor = 0;
    move_lines(number - 1);
}

// ── Couper, copier, coller des lignes entières ──
static void take_line(int cut)
{
    size_t start = line_start(cursor), end = line_end(cursor);
    size_t n = end - start, old = cut && cutting ? copied_length : 0;
    int has_newline = end < length;
    if (cut && !n && !has_newline)      // la dernière ligne, vide
        return;
    char *bytes = malloc(old + n + 1);
    if (!bytes) {
        out_of_memory();
        return;
    }
    if (old)
        memcpy(bytes, copied, old);
    memcpy(bytes + old, text + start, n);
    bytes[old + n] = '\n';
    if (cut && !change(start, n + (size_t)has_newline, "", 0)) {
        free(bytes);
        return;
    }
    free(copied);
    copied = bytes;
    copied_length = old + n + 1;
    if (!cut)
        snprintf(message, sizeof(message), "Line copied: Ctrl+V pastes it");
}

static void new_line(void)
{
    // Commencer sous le début de la ligne précédente
    size_t start = line_start(cursor), n = 0;
    while (start + n < cursor && (text[start + n] == ' ' || text[start + n] == '\t'))
        n++;
    char *bytes = malloc(n + 1);
    if (!bytes) {
        out_of_memory();
        return;
    }
    bytes[0] = '\n';
    memcpy(bytes + 1, text + start, n);
    change(cursor, 0, bytes, n + 1);
    free(bytes);
}

int main(int argc, char **argv)
{
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        fprintf(stderr, "usage: edit [FILE]\n");
        return 2;
    }
    if (argc == 2 && strlen(argv[1]) >= sizeof(path))
        return complain("edit", argv[1], ENAMETOOLONG);
    if (argc == 2)
        memcpy(path, argv[1], strlen(argv[1]) + 1);
    int error = load();
    if (!error && screen_open() < 0) {
        fprintf(stderr, "edit: it needs the whole screen\n");
        return 1;
    }
    if (error)
        return complain("edit", path, error);
    // Ctrl+C et Ctrl+Z ne doivent pas nous arrêter : ce sont des touches comme les autres
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);

    for (;;) {
        show();
        int key = screen_key(0);
        int kept_goal = goal, was_typing = typing;
        *message = 0;
        goal = -1;
        typing = 0;
        if (key != CTRL_X)
            cutting = 0;
        switch (key) {
        case KEY_LEFT:
            cursor = before(cursor);
            break;
        case KEY_RIGHT:
            cursor = after(cursor);
            break;
        case KEY_UP: case KEY_DOWN:
            goal = kept_goal;
            move_lines(key == KEY_UP ? -1 : 1);
            break;
        case KEY_PAGE_UP: case KEY_PAGE_DOWN:
            goal = kept_goal;
            move_lines(key == KEY_PAGE_UP ? 1 - height() : height() - 1);
            break;
        case KEY_HOME:
            cursor = line_start(cursor);
            break;
        case KEY_END:
            cursor = line_end(cursor);
            break;
        case '\b':
            change(before(cursor), cursor - before(cursor), "", 0);
            break;
        case KEY_DELETE:
            change(cursor, after(cursor) - cursor, "", 0);
            break;
        case '\n':
            new_line();
            break;
        case CTRL_X: case CTRL_C:
            take_line(key == CTRL_X);
            cutting = key == CTRL_X;
            break;
        case CTRL_V:
            // Au-dessus de la ligne, comme elle y était
            if (copied)
                change(line_start(cursor), 0, copied, copied_length);
            break;
        case CTRL_Z:
            undo();
            break;
        case CTRL_Y:
            redo();
            break;
        case CTRL_F:
            find();
            break;
        case CTRL_N:
            if (*wanted)
                find_next();
            else
                find();
            break;
        case CTRL_G:
            go_to_line();
            break;
        case CTRL_S:
            save();
            break;
        case CTRL_Q:
            if (!may_quit())
                break;
            screen_close();
            return 0;
        default:
            if (key < 0) {              // plus de clavier
                screen_close();
                return 1;
            }
            if ((key >= ' ' && key < KEY_UP) || key == '\t') {
                char bytes[4];
                typing = was_typing;
                if (change(cursor, 0, bytes, put_character((uint32_t)key, bytes)))
                    typing = 1;
            }
        }
    }
}
