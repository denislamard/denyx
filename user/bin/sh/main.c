// sh : la boucle du shell. La liste des fichiers est dans sh.h.
#include "sh.h"

int interactive, last_code, interrupted;

// ── Petits outils ──
void *allocate(size_t size)
{
    void *p = malloc(size);
    if (!p) {
        fprintf(stderr, "sh: out of memory\n");
        exit(2);
    }
    return memset(p, 0, size);
}

char *copy_text(const char *s, size_t length)
{
    char *copy = allocate(length + 1);
    memcpy(copy, s, length);
    return copy;
}

void text_add(struct text *t, const char *s, size_t n)
{
    if (t->length + n + 1 > t->room) {
        size_t room = 2 * (t->length + n + 16);
        char *bigger = allocate(room);
        if (t->length)
            memcpy(bigger, t->s, t->length);
        free(t->s);
        t->s = bigger;
        t->room = room;
    }
    memcpy(t->s + t->length, s, n);
    t->length += n;
    t->s[t->length] = 0;
}

void text_put(struct text *t, char c)
{
    text_add(t, &c, 1);
}

void list_add(struct list *l, char *item)
{
    if (l->count + 2 > l->room) {
        int room = 2 * l->room + 8;
        char **bigger = allocate((size_t)room * sizeof(*bigger));
        if (l->count)
            memcpy(bigger, l->items, (size_t)l->count * sizeof(*bigger));
        free(l->items);
        l->items = bigger;
        l->room = room;
    }
    l->items[l->count++] = item;
    l->items[l->count] = 0;
}

void list_sort(struct list *l)
{
    for (int i = 1; i < l->count; i++) {
        char *item = l->items[i];
        int k = i;
        for (; k > 0 && strcmp(l->items[k - 1], item) > 0; k--)
            l->items[k] = l->items[k - 1];
        l->items[k] = item;
    }
}

void list_free(struct list *l)
{
    for (int i = 0; i < l->count; i++)
        free(l->items[i]);
    free(l->items);
    *l = (struct list){ 0 };
}

// ── D'où viennent les lignes ──
struct source {
    struct source *outer;               // « source » en lit un autre au milieu
    int fd;                             // -1 = un texte déjà là (sh -c)
    int keyboard;
    const char *rest;                   // pour un texte
    char buffer[512];
    long length, next;
};
static struct source *current;

void close_scripts(void)
{
    for (struct source *s = current; s; s = s->outer)
        if (s->fd > 2)
            close(s->fd);
    current = 0;
}

int shell_pid;

// L'invite : qui on est, en vert, ou en rouge pour root, et dans quel dossier, avec ~
// pour le sien
static char *next_line(struct source *s, int continued)
{
    if (s->keyboard) {
        char path[PATH_MAX], prompt[PATH_MAX + USER_NAME_SIZE + 32];
        if (continued)
            snprintf(prompt, sizeof(prompt), "> ");
        else {
            const char *home = get_variable("HOME");
            size_t n = home ? strlen(home) : 0;
            if (!getcwd(path, sizeof(path)))
                path[0] = 0;
            int inside = n > 1 && strncmp(path, home, n) == 0 && (!path[n] || path[n] == '/');
            snprintf(prompt, sizeof(prompt), "\033[1;%dm%s@denyx\033[0m:%s%s> ",
                     geteuid() ? 32 : 31, user_name(geteuid()),
                     inside ? "~" : "", inside ? path + n : path);
        }
        return edit_line(prompt);
    }
    if (s->fd < 0) {
        if (!s->rest)
            return 0;
        const char *line = s->rest, *end = strchr(line, '\n');
        s->rest = end ? end + 1 : 0;
        return copy_text(line, end ? (size_t)(end - line) : strlen(line));
    }
    struct text line = { 0 };
    for (;;) {
        if (s->next == s->length) {
            s->next = 0;
            s->length = read(s->fd, s->buffer, sizeof(s->buffer));
            if (s->length <= 0) {
                s->length = 0;
                return line.s;          // 0 si rien n'a été lu : c'est la fin
            }
        }
        char c = s->buffer[s->next++];
        if (c == '\n') {
            text_add(&line, "", 0);
            return line.s;
        }
        text_put(&line, c);
    }
}

// Lit et exécute jusqu'à la fin. Une commande peut tenir sur plusieurs lignes : tant
// qu'elle n'est pas complète, on ajoute la suivante et on recommence.
static int run_source(struct source *s)
{
    struct text command = { 0 };
    s->outer = current;
    current = s;
    for (;;) {
        if (s->keyboard) {
            interrupted = 0;
            jobs_update(0);
            if (!command.length)
                jobs_announce();
        }
        char *line = next_line(s, command.length > 0);
        if (interrupted) {              // Ctrl+C
            free(line);
            command.length = 0;
            last_code = 128 + SIGINT;
            if (s->keyboard)
                continue;
            break;
        }
        if (!line && s->keyboard && jobs_stopped()) {
            static int warned;
            if (!warned++) {
                fprintf(stderr, "sh: some commands are stopped (try jobs). Ctrl+D again to leave.\n");
                continue;
            }
        }
        if (!line) {
            if (command.length) {
                fprintf(stderr, "sh: the end of the command is missing\n");
                last_code = 2;
            }
            break;
        }
        if (s->keyboard)
            history_add(line);
        if (command.length)
            text_put(&command, '\n');
        text_add(&command, line, strlen(line));
        free(line);

        struct node *tree;
        void *mark = save_tree();
        enum parse_result result = parse(command.s, &tree);
        if (result == PARSED)
            run(tree);
        else if (result == WRONG)
            last_code = 2;
        restore_tree(mark);
        if (result == EMPTY || result != INCOMPLETE)
            command.length = 0;
        if (interrupted && !s->keyboard)
            break;
        if (to_leave)                   // break dans un fichier lu par source
            break;
    }
    free(command.s);
    current = s->outer;
    return last_code;
}

int run_text(const char *text)
{
    struct source s = { .fd = -1, .rest = text };
    return run_source(&s);
}

int run_file(const char *path)
{
    struct source s = { .fd = open(path, O_RDONLY) };
    if (s.fd < 0)
        return last_code = complain("sh", path, errno);
    last_code = 0;
    run_source(&s);
    close(s.fd);
    return last_code;
}

// Le shell qui a le clavier : son propre groupe, au premier plan, et insensible à
// Ctrl+C et Ctrl+Z, qui sont pour les commandes.
static void take_keyboard(void)
{
    while (tcgetpgrp(0) != getpgrp())   // lancé avec & : attendre fg
        kill(-getpgrp(), SIGTTIN);
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    setpgid(0, 0);
    tcsetpgrp(0, getpid());
    interactive = 1;
}

int main(int argc, char **argv)
{
    int columns, rows;
    shell_pid = getpid();
    variables_init();
    parameters = argv;
    parameter_count = 0;
    if (argc > 1 && strcmp(argv[1], "-c") == 0) {
        if (argc < 3) {
            fprintf(stderr, "usage: sh [FILE [ARGUMENT...]]   or   sh -c COMMAND\n");
            return 2;
        }
        run_text(argv[2]);
        traps_run_exit();
        return last_code;
    }
    if (argc > 1) {
        parameters = argv + 1;          // $0 est le nom du script
        parameter_count = argc - 2;
        run_file(argv[1]);
        traps_run_exit();
        return last_code;
    }
    struct source s = { .fd = 0, .keyboard = console_size(0, &columns, &rows) == 0 };
    if (!s.keyboard) {
        run_source(&s);
        traps_run_exit();
        return last_code;
    }

    take_keyboard();
    history_load();
    char path[PATH_MAX];
    struct stat info;
    const char *home = get_variable("HOME");
    snprintf(path, sizeof(path), "%s/.shrc", home ? home : "");
    if (stat(path, &info) == 0)         // alias et variables de l'utilisateur
        run_file(path);
    run_source(&s);
    traps_run_exit();
    return last_code;
}
