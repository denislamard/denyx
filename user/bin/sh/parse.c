// sh : du texte à un arbre
//
// Une fonction par niveau, de la plus large à la plus serrée : une suite de
// commandes, puis « && » et « || », puis « | », puis une commande. Chacune appelle la
// suivante, et une commande comme « if » rappelle la première.
#include "sh.h"

// ── La mémoire des arbres ──
// Tout est libéré d'un coup : on garde seulement la chaîne de ce qui est alloué
struct block {
    struct block *next;
    _Alignas(16) char data[];
};
static struct block *blocks;

static void *tree_allocate(size_t size)
{
    struct block *b = allocate(sizeof(*b) + size);
    b->next = blocks;
    blocks = b;
    return b->data;
}

void *save_tree(void)
{
    return blocks;
}

void restore_tree(void *mark)
{
    while (blocks != mark) {
        struct block *next = blocks->next;
        free(blocks);
        blocks = next;
    }
}

static char *tree_text(const char *s, size_t length)
{
    char *copy = tree_allocate(length + 1);
    memcpy(copy, s, length);
    return copy;
}

// ── Les mots ──
enum token { END, WORD, REDIRECT, NEWLINE, PIPE, AMPERSAND, SEMICOLON, AND_IF, OR_IF };

static const char *input, *at;          // tout le texte, et où on en est
static enum token token;                // le morceau actuel
static const char *token_start, *previous_end;
static char *word;                      // pour WORD
static struct redirect *redirect;       // pour REDIRECT, sans sa cible
static enum parse_result problem;       // PARSED tant que tout va bien

// Les alias en cours : le leur texte ne doit pas les remplacer encore
static struct { const char *name; size_t rest; } active[16];
static int active_count;

static void fail(enum parse_result result)
{
    if (problem != PARSED)
        return;
    problem = result;
    if (result == WRONG) {
        int length = 0;
        while (token_start[length] && token_start[length] != '\n' && length < 20)
            length++;
        if (length)
            fprintf(stderr, "sh: cannot understand this line, near: %s\n",
                    tree_text(token_start, (size_t)length));
        else
            fprintf(stderr, "sh: cannot understand this line, near its end\n");
    }
}

// Avance après un mot. Renvoie 0 s'il manque un guillemet.
static int skip_word(void)
{
    for (char quote = 0;; at++) {
        if (!*at)
            return !quote;
        if (*at == '\\' && quote != '\'') {
            if (!at[1])
                return 0;
            at++;
        } else if (quote) {
            if (*at == quote)
                quote = 0;
        } else if (*at == '\'' || *at == '"')
            quote = *at;
        else if (strchr(" \t\n|<>;&", *at))
            return 1;
    }
}

static void next(void)
{
    previous_end = at;
    while (*at == ' ' || *at == '\t' || (*at == '\\' && at[1] == '\n'))
        at += *at == '\\' ? 2 : 1;
    if (*at == '#')
        while (*at && *at != '\n')
            at++;
    token_start = at;
    if (!*at) {
        token = END;
        return;
    }
    const char *c = at;                 // « 2> » : un nombre collé devant
    while (*c >= '0' && *c <= '9')
        c++;
    if ((*c == '<' || *c == '>') && c - at <= 2) {
        redirect = tree_allocate(sizeof(*redirect));
        redirect->fd = *c == '>';
        if (c > at)
            for (redirect->fd = 0; at < c; at++)
                redirect->fd = redirect->fd * 10 + *at - '0';
        redirect->kind = *c == '<' ? FROM_FILE : TO_FILE;
        at = c + 1;
        if (*c == '>' && *at == '>')
            redirect->kind = APPEND_FILE, at++;
        else if (*c == '>' && *at == '&')
            redirect->kind = TO_FD, at++;
        token = REDIRECT;
        return;
    }
    static const struct { char c; enum token one, two; } signs[] = {
        { '\n', NEWLINE, NEWLINE }, { '|', PIPE, OR_IF }, { '&', AMPERSAND, AND_IF },
        { ';', SEMICOLON, SEMICOLON },
    };
    for (unsigned i = 0; i < sizeof(signs) / sizeof(signs[0]); i++)
        if (*at == signs[i].c) {
            int twice = signs[i].one != signs[i].two && at[1] == *at;
            token = twice ? signs[i].two : signs[i].one;
            at += 1 + twice;
            return;
        }
    token = WORD;
    if (!skip_word())
        fail(INCOMPLETE);
    word = tree_text(token_start, (size_t)(at - token_start));
}

static int is_word(const char *text)
{
    return token == WORD && strcmp(word, text) == 0;
}

int is_keyword(const char *s)
{
    static const char *const keywords[] = { "if", "then", "elif", "else", "fi", "while",
                                            "until", "for", "in", "do", "done", "!" };
    for (unsigned i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++)
        if (strcmp(s, keywords[i]) == 0)
            return 1;
    return 0;
}

// Le mot actuel commence une commande : si c'est un alias, on met son texte à sa
// place dans la ligne et on relit.
static void replace_alias(void)
{
    const char *value;
    while (token == WORD && problem == PARSED && !is_keyword(word) && (value = get_alias(word))) {
        size_t rest = strlen(at), before = (size_t)(token_start - input);
        while (active_count && rest < active[active_count - 1].rest)
            active_count--;             // on a dépassé le texte de celui-là
        for (int i = 0; i < active_count; i++)
            if (strcmp(active[i].name, word) == 0)
                return;
        if (active_count == sizeof(active) / sizeof(active[0]))
            return;
        active[active_count].name = word;
        active[active_count++].rest = rest;

        size_t length = strlen(value);
        char *line = tree_allocate(before + length + rest + 1);
        memcpy(line, input, before);
        memcpy(line + before, value, length);
        memcpy(line + before + length, at, rest);
        size_t end = (size_t)(previous_end - input);
        input = line;
        at = line + before;
        next();
        previous_end = input + end;
    }
}

// ── La grammaire ──
static struct node *new_node(enum node_kind kind, struct node *a, struct node *b)
{
    struct node *n = tree_allocate(sizeof(*n));
    n->kind = kind;
    n->a = a;
    n->b = b;
    return n;
}

static struct node *parse_list(int nested);

static void skip_newlines(void)
{
    while (token == NEWLINE && problem == PARSED)
        next();
}

// Il faut ce mot-ci. S'il n'y a plus rien, il viendra peut-être à la ligne suivante.
static void expect(const char *text)
{
    if (is_word(text))
        next();
    else
        fail(token == END ? INCOMPLETE : WRONG);
}

static struct node *parse_if(void)              // après « if » ou « elif »
{
    struct node *n = new_node(IF, 0, 0);
    n->a = parse_list(1);
    expect("then");
    n->b = parse_list(1);
    if (is_word("elif")) {
        next();
        n->c = parse_if();              // il lit aussi le « fi »
        return n;
    }
    if (is_word("else")) {
        next();
        n->c = parse_list(1);
    }
    expect("fi");
    return n;
}

static struct node *parse_for(void)
{
    struct node *n = new_node(FOR, 0, 0);
    if (token != WORD || !is_name(word, strlen(word))) {
        fail(token == END ? INCOMPLETE : WRONG);
        return n;
    }
    n->name = word;
    next();
    skip_newlines();
    if (is_word("in")) {
        struct word **end = &n->words;
        for (next(); token == WORD && problem == PARSED; next()) {
            *end = tree_allocate(sizeof(**end));
            (*end)->text = word;
            end = &(*end)->next;
        }
    } else {                            // sans « in » : les paramètres du script
        n->words = tree_allocate(sizeof(*n->words));
        n->words->text = tree_text("\"$@\"", 4);
    }
    if (token == SEMICOLON)
        next();
    skip_newlines();
    expect("do");
    n->b = parse_list(1);
    expect("done");
    return n;
}

static int parse_redirect(struct redirect ***end)
{
    if (token != REDIRECT)
        return 0;
    struct redirect *r = redirect;
    next();
    if (token != WORD) {
        fail(WRONG);
        return 0;
    }
    r->target = word;
    **end = r;
    *end = &r->next;
    next();
    return 1;
}

static struct node *parse_command(void)
{
    struct node *n;
    replace_alias();
    int compound = 1;
    if (is_word("if")) {
        next();
        n = parse_if();
    } else if (is_word("while") || is_word("until")) {
        n = new_node(is_word("while") ? WHILE : UNTIL, 0, 0);
        next();
        n->a = parse_list(1);
        expect("do");
        n->b = parse_list(1);
        expect("done");
    } else if (is_word("for")) {
        next();
        n = parse_for();
    } else {
        n = new_node(SIMPLE, 0, 0);
        compound = 0;
    }
    struct word **words = &n->words, **assignments = &n->assignments;
    struct redirect **redirects = &n->redirects;
    if (!compound && token == WORD && is_keyword(word))
        fail(WRONG);
    while (problem == PARSED) {
        if (parse_redirect(&redirects))
            continue;
        if (token != WORD || compound)
            break;
        // NOM=valeur avant la commande ; après, c'est un argument
        const char *equal = strchr(word, '=');
        struct word ***end = !n->words && equal && is_name(word, (size_t)(equal - word))
                           ? &assignments : &words;
        **end = tree_allocate(sizeof(***end));
        (**end)->text = word;
        *end = &(**end)->next;
        next();
        if (!n->words)
            replace_alias();
    }
    if (!compound && !n->words && !n->assignments && !n->redirects)
        fail(token == END ? INCOMPLETE : WRONG);
    return n;
}

static struct node *parse_pipeline(void)
{
    replace_alias();
    if (is_word("!")) {
        next();
        return new_node(NOT, parse_pipeline(), 0);
    }
    struct node *first = parse_command(), *last = first;
    if (token != PIPE)
        return first;
    while (token == PIPE && problem == PARSED) {
        next();
        skip_newlines();
        last = last->next = parse_command();
    }
    return new_node(PIPELINE, first, 0);
}

static struct node *parse_and_or(void)
{
    struct node *n = parse_pipeline();
    while ((token == AND_IF || token == OR_IF) && problem == PARSED) {
        enum node_kind kind = token == AND_IF ? AND : OR;
        next();
        skip_newlines();
        n = new_node(kind, n, parse_pipeline());
    }
    return n;
}

// `nested` : à l'intérieur d'un if ou d'une boucle, dont le mot de la fin arrête la
// liste. Elle ne peut alors pas être vide.
static struct node *parse_list(int nested)
{
    struct node *list = 0, **end = &list;
    for (;;) {
        skip_newlines();
        if (token == END || problem != PARSED)
            break;
        if (nested && (is_word("then") || is_word("elif") || is_word("else") || is_word("fi")
                       || is_word("do") || is_word("done")))
            break;
        size_t start = (size_t)(token_start - input);
        struct node *n = parse_and_or();
        if (problem != PARSED)
            break;
        size_t length = (size_t)(previous_end - input) - start;
        n->source = tree_text(input + start, length);
        for (char *c = n->source; *c; c++)
            if (*c == '\n')
                *c = ' ';
        if (token == AMPERSAND) {
            char *source = n->source;
            n = new_node(BACKGROUND, n, 0);
            n->source = source;
        }
        // Une chaîne de SEQUENCE : chaque nœud a une commande et la suite
        *end = new_node(SEQUENCE, n, 0);
        end = &(*end)->b;
        if (token == AMPERSAND || token == SEMICOLON || token == NEWLINE)
            next();
        else if (token != END && !(nested && token == WORD))
            fail(WRONG);
    }
    if (nested && !list)
        fail(token == END ? INCOMPLETE : WRONG);
    return list;
}

enum parse_result parse(const char *text, struct node **tree)
{
    input = at = previous_end = text;
    problem = PARSED;
    active_count = 0;
    next();
    *tree = parse_list(0);
    if (problem == PARSED && !*tree)
        return EMPTY;
    return problem;
}
