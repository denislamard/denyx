// sh : remplacer $NOM, * et ?, et enlever les guillemets
//
// Un mot tapé peut en donner plusieurs : « *.txt », ou une variable qui contient des
// espaces. Entre guillemets, il n'en donne qu'un. Pendant le travail, un caractère
// qui ne doit plus rien vouloir dire (l'étoile de "*") porte un « \ » devant lui.
#include "sh.h"

struct field {
    struct text text;
    int exists;                         // "" est un mot, bien que vide
    int pattern;                        // contient un vrai * ou ?
    struct list *out;                   // 0 = un seul mot, ne rien découper
};

static void add_quoted(struct field *f, const char *s)
{
    for (; *s; s++) {
        if (strchr("\\*?[", *s))
            text_put(&f->text, '\\');
        text_put(&f->text, *s);
    }
    f->exists = 1;
}

static void remove_marks(char *s)
{
    char *to = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1])
            s++;
        *to++ = *s;
    }
    *to = 0;
}

// ── Les noms de fichiers ──
static int has_pattern(const char *s, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (s[i] == '\\')
            i++;
        else if (s[i] == '*' || s[i] == '?')
            return 1;
    return 0;
}

// Cherche un morceau du chemin après l'autre. `done` est la partie déjà trouvée.
static void find_files(const char *done, const char *pattern, struct list *out)
{
    struct text path = { 0 };
    text_add(&path, done, strlen(done));
    size_t length = 0;
    for (;;) {                          // recopier ce qui n'a ni * ni ?
        while (*pattern == '/')
            text_put(&path, *pattern++);
        length = 0;
        while (pattern[length] && pattern[length] != '/')
            length++;
        if (!length || has_pattern(pattern, length))
            break;
        char *plain = copy_text(pattern, length);
        remove_marks(plain);
        text_add(&path, plain, strlen(plain));
        free(plain);
        pattern += length;
    }
    if (!length) {                      // plus rien à chercher
        struct stat info;
        if (stat(path.s, &info) == 0)
            list_add(out, path.s);
        else
            free(path.s);
        return;
    }
    char *part = copy_text(pattern, length);
    DIR *d = opendir(path.length ? path.s : ".");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' && part[0] != '.')      // les fichiers cachés
            continue;
        if (fnmatch(part, e->d_name, 0) || (pattern[length] && e->d_type != DT_DIR))
            continue;
        struct text found = { 0 };
        text_add(&found, path.s, path.length);
        text_add(&found, e->d_name, strlen(e->d_name));
        if (pattern[length]) {
            find_files(found.s, pattern + length, out);
            free(found.s);
        } else
            list_add(out, found.s);
    }
    if (d)
        closedir(d);
    free(part);
    free(path.s);
}

static void end_field(struct field *f)
{
    if (f->exists) {
        struct list found = { 0 };
        text_add(&f->text, "", 0);
        if (f->pattern)
            find_files("", f->text.s, &found);
        list_sort(&found);
        for (int i = 0; i < found.count; i++)
            list_add(f->out, found.items[i]);
        free(found.items);
        if (found.count)
            free(f->text.s);
        else {                          // aucun fichier : le texte reste tel quel
            remove_marks(f->text.s);
            list_add(f->out, f->text.s);
        }
    }
    f->text = (struct text){ 0 };
    f->exists = f->pattern = 0;
}

// ── Les variables ──
static void add_value(struct field *f, const char *value, int quoted)
{
    if (quoted || !f->out) {
        int exists = f->exists;
        add_quoted(f, value);
        f->exists = exists || quoted || *value;
        return;
    }
    for (; *value; value++) {
        if (strchr(" \t\n", *value)) {
            end_field(f);
            continue;
        }
        if (*value == '*' || *value == '?')
            f->pattern = 1;
        if (*value == '\\')
            text_put(&f->text, '\\');
        text_put(&f->text, *value);
        f->exists = 1;
    }
}

// Après un « $ ». Renvoie où continuer.
static const char *add_variable(struct field *f, const char *s, int quoted)
{
    char number[24];
    if (*s == '@' || *s == '*') {
        // "$@" garde chaque paramètre entier, avec ses espaces
        for (int i = 1; i <= parameter_count; i++) {
            if (i > 1 && quoted && *s == '@' && f->out)
                end_field(f);
            else if (i > 1)
                add_value(f, " ", quoted);
            add_value(f, parameters[i], quoted);
        }
        return s + 1;
    }
    long value = *s == '?' ? last_code : *s == '#' ? parameter_count
               : *s == '$' ? shell_pid : last_background;
    if (*s && strchr("?#$!", *s)) {
        snprintf(number, sizeof(number), "%ld", value);
        add_value(f, number, quoted);
        return s + 1;
    }
    if (*s >= '0' && *s <= '9') {
        if (*s - '0' <= parameter_count)
            add_value(f, parameters[*s - '0'], quoted);
        return s + 1;
    }
    const char *name = s + (*s == '{');
    size_t length = 0;
    while (is_name(name, length + 1))
        length++;
    if (!length || (*s == '{' && name[length] != '}')) {
        add_quoted(f, "$");             // pas une variable : un simple $
        return s;
    }
    char *copy = copy_text(name, length);
    const char *text = get_variable(copy);
    free(copy);
    if (text)
        add_value(f, text, quoted);
    return name + length + (*s == '{');
}

static void expand(struct field *f, const char *s)
{
    char quote = 0, one[2] = { 0 };
    if (*s == '~' && (!s[1] || s[1] == '/')) {
        const char *home = get_variable("HOME");
        add_quoted(f, home ? home : "/");
        s++;
    }
    while (*s) {
        if (quote ? *s == quote : *s == '\'' || *s == '"') {
            // "$@" sans paramètre ne donne rien du tout
            if (!quote && !parameter_count && strncmp(s, "\"$@\"", 4) == 0) {
                s += 4;
                continue;
            }
            f->exists = 1;
            quote = quote ? 0 : *s;
            s++;
        } else if (*s == '$' && quote != '\'')
            s = add_variable(f, s + 1, quote != 0);
        else if (*s == '\\' && quote != '\'' && s[1]
                 && (!quote || strchr("\"\\$\n", s[1]))) {
            one[0] = s[1];
            if (*one != '\n')           // « \ » en fin de ligne : la ligne continue
                add_quoted(f, one);
            s += 2;
        } else {
            if (!quote && (*s == '*' || *s == '?')) {
                f->pattern = 1;
                f->exists = 1;
                text_put(&f->text, *s);
            } else {
                one[0] = *s;
                add_quoted(f, one);
            }
            s++;
        }
    }
}

char *expand_one(const char *text)
{
    struct field f = { 0 };
    expand(&f, text);
    text_add(&f.text, "", 0);
    remove_marks(f.text.s);
    return f.text.s;
}

void expand_words(const struct word *w, struct list *out)
{
    const char *first = w ? w->text : "";
    int declares = strcmp(first, "export") == 0 || strcmp(first, "alias") == 0;
    for (; w; w = w->next) {
        // export NOM=$x : une valeur reste entière, même avec des espaces
        const char *equal = strchr(w->text, '=');
        if (declares && equal && equal != w->text) {
            list_add(out, expand_one(w->text));
            continue;
        }
        struct field f = { .out = out };
        expand(&f, w->text);
        end_field(&f);
    }
}
