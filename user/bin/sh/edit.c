// sh : taper une ligne
//
// Le noyau nous donne chaque touche ; c'est à nous de tenir l'écran à jour, avec les
// séquences décrites dans kernel/console/console.h.
#include "sh.h"

enum { CTRL_A = 1, CTRL_C = 3, CTRL_D = 4, CTRL_E = 5, TAB = 9, CTRL_K = 11, CTRL_L = 12,
       CTRL_U = 21, CTRL_W = 23 };

static struct text line;                // ce qui est tapé
static size_t cursor;                   // où, en octets
static int cell;                        // où est le curseur de l'écran, en cases
static int columns;                     //     depuis le début de l'invite
static const char *shown_prompt;

// ── L'historique ──
#define HISTORY_LIMIT 500

static struct list history;             // la plus ancienne d'abord

static int history_path(char path[PATH_MAX])
{
    const char *home = get_variable("HOME");
    snprintf(path, PATH_MAX, "%s/.sh_history", home ? home : "");
    return home != 0;
}

static void history_write(int flags, int from)
{
    char path[PATH_MAX];
    FILE *f = history_path(path) ? fopen(path, flags == O_APPEND ? "a" : "w") : 0;
    if (!f)
        return;
    for (int i = from; i < history.count; i++)
        fprintf(f, "%s\n", history.items[i]);
    fclose(f);
}

static void history_keep(char *item)
{
    list_add(&history, item);
    if (history.count > HISTORY_LIMIT) {
        free(history.items[0]);
        memmove(history.items, history.items + 1, (size_t)history.count * sizeof(char *));
        history.count--;
    }
}

void history_load(void)
{
    char path[PATH_MAX], buffer[512];
    struct text item = { 0 };
    int fd = history_path(path) ? open(path, O_RDONLY) : -1, count = 0;
    ssize_t n;
    while (fd >= 0 && (n = read(fd, buffer, sizeof(buffer))) > 0)
        for (ssize_t i = 0; i < n; i++)
            if (buffer[i] != '\n')
                text_put(&item, buffer[i]);
            else if (item.length) {
                history_keep(item.s);
                item = (struct text){ 0 };
                count++;
            }
    free(item.s);
    if (fd >= 0)
        close(fd);
    if (count > 2 * HISTORY_LIMIT)      // il s'allonge à chaque commande : le raccourcir
        history_write(O_TRUNC, 0);
}

void history_add(const char *text)
{
    size_t blank = 0;
    while (text[blank] == ' ')
        blank++;
    if (!text[blank] || (history.count && !strcmp(history.items[history.count - 1], text)))
        return;
    history_keep(copy_text(text, strlen(text)));
    history_write(O_APPEND, history.count - 1);
}

int history_show(void)
{
    for (int i = 0; i < history.count; i++)
        printf("%5d  %s\n", i + 1, history.items[i]);
    return 0;
}

void history_clear(void)
{
    list_free(&history);
    history_write(O_TRUNC, 0);
}

// ── L'écran ──
static int is_start(char c)             // le premier octet d'un caractère, en UTF-8
{
    return (c & 0xC0) != 0x80;
}

static int width(const char *s, size_t length)
{
    int n = 0;
    for (size_t i = 0; i < length; i++)
        n += is_start(s[i]);
    return n;
}

// Les couleurs de l'invite (« ESC [ ... m ») ne prennent pas de place à l'écran
static int prompt_width(void)
{
    int n = 0;
    for (const char *s = shown_prompt; *s; s++)
        if (*s == '\033')
            while (s[1] && *s != 'm')
                s++;
        else
            n += is_start(*s);
    return n;
}

// Le curseur peut avoir changé de ligne : on calcule en lignes et colonnes
static void move_to(int wanted)
{
    int down = wanted / columns - cell / columns, right = wanted % columns - cell % columns;
    if (down)
        printf("\033[%d%c", down < 0 ? -down : down, down < 0 ? 'A' : 'B');
    if (right)
        printf("\033[%d%c", right < 0 ? -right : right, right < 0 ? 'D' : 'C');
    cell = wanted;
}

// Écrit la ligne à partir de `from`, que le curseur de l'écran a déjà atteint
static void write_from(size_t from)
{
    size_t length = line.length - from;
    fwrite(line.s + from, 1, length, stdout);
    cell += width(line.s + from, length);
    // Arrivé au bord, l'écran ne passe à la ligne qu'au caractère suivant
    if (length && cell % columns == 0)
        printf(" \r");
}

static int cell_of(size_t position)
{
    return prompt_width() + width(line.s, position);
}

static void redraw(size_t from)         // la ligne a changé après `from`
{
    move_to(cell_of(from));
    printf("\033[J");
    write_from(from);
    move_to(cell_of(cursor));
}

static void show_prompt(void)
{
    cell = prompt_width();
    printf("%s", shown_prompt);
    if (cell % columns == 0)
        printf(" \r");
    write_from(0);
    move_to(cell_of(cursor));
}

// ── Changer la ligne ──
static void insert(const char *s, size_t n)
{
    size_t after = line.length - cursor, from = cursor;
    text_add(&line, s, n);              // à la fin, pour faire la place
    memmove(line.s + cursor + n, line.s + cursor, after);
    memcpy(line.s + cursor, s, n);
    cursor += n;
    if (after)
        redraw(from);
    else
        write_from(from);
}

static void erase(size_t from, size_t to)
{
    memmove(line.s + from, line.s + to, line.length - to + 1);
    line.length -= to - from;
    cursor = from;
    redraw(from);
}

static void replace(const char *s)
{
    line.length = 0;
    text_add(&line, s, strlen(s));
    cursor = line.length;
    redraw(0);
}

static size_t before(size_t i)
{
    while (i > 0 && !is_start(line.s[--i]))
        ;
    return i;
}

static size_t after(size_t i)
{
    if (i < line.length)
        for (i++; i < line.length && !is_start(line.s[i]); i++)
            ;
    return i;
}

static void insert_character(uint32_t c)
{
    char bytes[3];
    size_t n = 0;
    if (c < 0x80)
        bytes[n++] = (char)c;
    else {
        if (c < 0x800)
            bytes[n++] = (char)(0xC0 | c >> 6);
        else {
            bytes[n++] = (char)(0xE0 | c >> 12);
            bytes[n++] = (char)(0x80 | (c >> 6 & 0x3F));
        }
        bytes[n++] = (char)(0x80 | (c & 0x3F));
    }
    insert(bytes, n);
}

// ── Tab ──
static void add_files(struct list *out, const char *folder, const char *start, int programs)
{
    DIR *d = opendir(*folder ? folder : ".");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, start, strlen(start)) || (e->d_name[0] == '.' && *start != '.'))
            continue;
        if (programs && e->d_type != DT_REG)
            continue;
        struct text name = { 0 };
        text_add(&name, e->d_name, strlen(e->d_name));
        if (e->d_type == DT_DIR)
            text_put(&name, '/');
        list_add(out, name.s);
    }
    if (d)
        closedir(d);
}

static void show_choices(const struct list *found)
{
    int widest = 0;
    for (int i = 0; i < found->count; i++) {
        int w = width(found->items[i], strlen(found->items[i]));
        widest = w > widest ? w : widest;
    }
    int per_line = columns / (widest + 2);
    cursor = line.length;
    move_to(cell_of(cursor));
    for (int i = 0; i < found->count; i++) {
        if (i % (per_line ? per_line : 1) == 0)
            printf("\n");
        printf("%s", found->items[i]);
        for (int w = width(found->items[i], strlen(found->items[i])); w < widest + 2; w++)
            printf(" ");
    }
    printf("\n");
    show_prompt();
}

static void complete(void)
{
    // Le mot à gauche du curseur. Un « \ » protège le caractère suivant.
    size_t start = 0, first = 0;
    int new_command = 1;
    for (size_t i = 0; i < cursor; i++) {
        if (line.s[i] == '\\') {
            i++;
            continue;
        }
        if (strchr(" \t|&;<>", line.s[i])) {
            // Le premier mot après | ; ou & est une commande
            if (strchr("|&;", line.s[i]))
                new_command = 1;
            else if (i > start || strchr("<>", line.s[i]))
                new_command = 0;
            start = i + 1;
        }
    }
    char *word = copy_text(line.s + start, cursor - start), *typed = expand_one(word);
    free(word);
    for (size_t i = 0; typed[i]; i++)
        if (typed[i] == '/')
            first = i + 1;
    char *folder = copy_text(typed, first);
    const char *name = typed + first;

    struct list found = { 0 };
    if (new_command && !first) {
        list_builtins(&found, name);
        list_aliases(&found, name);
        const char *path = get_variable("PATH");
        while (path && *path) {
            const char *end = strchr(path, ':');
            char *one = copy_text(path, end ? (size_t)(end - path) : strlen(path));
            add_files(&found, one, name, 1);
            free(one);
            path = end ? end + 1 : 0;
        }
    } else
        add_files(&found, folder, name, 0);
    list_sort(&found);
    for (int i = 1; i < found.count; i++)       // kill est dans sh et dans /bin
        if (strcmp(found.items[i], found.items[i - 1]) == 0) {
            free(found.items[i]);
            memmove(&found.items[i], &found.items[i + 1],
                    (size_t)(found.count - i) * sizeof(char *));
            found.count--;
            i--;
        }

    // Ce que tous ont en commun peut déjà être écrit
    size_t common = found.count ? strlen(found.items[0]) : 0, known = strlen(name);
    for (int i = 1; i < found.count; i++)
        for (size_t k = 0; k < common; k++)
            if (found.items[i][k] != found.items[0][k])
                common = k;
    while (common > known && found.items[0][common] && !is_start(found.items[0][common]))
        common--;
    if (common > known || found.count == 1) {
        struct text rest = { 0 };
        for (const char *c = found.items[0] + known; c < found.items[0] + common; c++) {
            if (strchr(" \t|&;<>\\'\"$*?#", *c))
                text_put(&rest, '\\');
            text_put(&rest, *c);
        }
        if (found.count == 1 && found.items[0][common - 1] != '/')
            text_put(&rest, ' ');
        if (rest.length)
            insert(rest.s, rest.length);
        free(rest.s);
    } else if (found.count > 1)
        show_choices(&found);
    list_free(&found);
    free(folder);
    free(typed);
}

// ── La boucle ──
static int at;                          // quelle ligne de l'historique est montrée
static char *unfinished;                // celle qu'on tapait avant de remonter

static void browse(int wanted)
{
    if (wanted < 0 || wanted > history.count || wanted == at)
        return;
    if (at == history.count) {
        free(unfinished);
        unfinished = copy_text(line.s, line.length);
    }
    at = wanted;
    replace(at == history.count ? unfinished : history.items[at]);
}

char *edit_line(const char *prompt)
{
    int rows, result = 0;
    if (console_size(0, &columns, &rows) || columns < 1)
        columns = 80;
    shown_prompt = prompt;
    line = (struct text){ 0 };
    text_add(&line, "", 0);
    cursor = 0;
    at = history.count;
    printf("\033[0m\033[?25h");
    show_prompt();
    while (!result) {
        int key = read_key();
        size_t word = cursor;
        switch (key) {
        case '\n':
        case CTRL_C:
            result = key;
            break;
        case CTRL_D:
            if (!line.length)
                result = key;
            else if (cursor < line.length)
                erase(cursor, after(cursor));
            break;
        case '\b':
            if (cursor > 0)
                erase(before(cursor), cursor);
            break;
        case KEY_DELETE:
            if (cursor < line.length)
                erase(cursor, after(cursor));
            break;
        case KEY_LEFT:
            move_to(cell_of(cursor = before(cursor)));
            break;
        case KEY_RIGHT:
            move_to(cell_of(cursor = after(cursor)));
            break;
        case KEY_HOME: case CTRL_A:
            move_to(cell_of(cursor = 0));
            break;
        case KEY_END: case CTRL_E:
            move_to(cell_of(cursor = line.length));
            break;
        case KEY_UP:
            browse(at - 1);
            break;
        case KEY_DOWN:
            browse(at + 1);
            break;
        case TAB:
            complete();
            break;
        case CTRL_K:
            erase(cursor, line.length);
            break;
        case CTRL_U:
            erase(0, cursor);
            break;
        case CTRL_W:
            while (word > 0 && line.s[word - 1] == ' ')
                word--;
            while (word > 0 && line.s[word - 1] != ' ')
                word--;
            erase(word, cursor);
            break;
        case CTRL_L:
            printf("\033[2J\033[H");
            show_prompt();
            break;
        default:
            if (key < 0)                // plus de clavier à nous : on s'arrête
                result = CTRL_D;
            else if (key >= ' ' && key < 0x10000)
                insert_character((uint32_t)key);
        }
    }
    move_to(cell_of(line.length));
    printf(result == CTRL_C ? "^C\033[?25l\n" : "\033[?25l\n");
    interrupted = result == CTRL_C;
    if (result != CTRL_D)
        return line.s;
    free(line.s);
    return 0;
}
