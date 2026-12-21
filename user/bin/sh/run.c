// sh : parcourir l'arbre et lancer les programmes
#include "sh.h"

int loops, to_leave, to_continue;

static int stop(void)                   // faut-il abandonner la suite ?
{
    return interrupted || to_leave;
}

// ── Les redirections ──
// Pour une commande du shell lui-même (« set > fichier », « done < fichier »), il faut
// ensuite remettre les fichiers d'avant : on en garde une copie à un autre numéro.
struct saved {
    struct saved *outer;
    int fd, copy;                       // copy -1 : il n'était pas ouvert
};
static struct saved *saved_files;

void forget_saved_files(void)
{
    for (struct saved *s = saved_files; s; s = s->outer)
        if (s->copy >= 0)
            close(s->copy);
    saved_files = 0;
}

static void save(int fd)
{
    struct saved *s = allocate(sizeof(*s));
    s->fd = fd;
    s->copy = -1;
    struct stat info;
    if (fstat(fd, &info) == 0) {
        s->copy = open("/dev/null", O_RDONLY);          // un numéro libre
        if (s->copy >= 0 && dup2(fd, s->copy) < 0) {
            close(s->copy);
            s->copy = -1;
        }
    }
    s->outer = saved_files;
    saved_files = s;
}

static void restore(struct saved *mark)
{
    // Ce que printf garde encore va là où la commande écrivait, pas après
    fflush(stdout);
    fflush(stderr);
    while (saved_files != mark) {
        struct saved *s = saved_files;
        saved_files = s->outer;
        if (s->copy >= 0) {
            dup2(s->copy, s->fd);
            close(s->copy);
        } else
            close(s->fd);
        free(s);
    }
}

static int redirect(const struct redirect *r, int keep)
{
    for (; r; r = r->next) {
        char *target = expand_one(r->target);
        long fd;
        if (keep)
            save(r->fd);
        if (r->kind == TO_FD) {
            int ok = parse_number(target, &fd) && fd >= 0 && fd <= 0x7FFFFFFF;
            if (!ok)
                errno = EBADF;
            else
                ok = dup2((int)fd, r->fd) >= 0;
            if (!ok) {
                complain("sh", target, errno);
                free(target);
                return 1;
            }
        } else {
            int flags = r->kind == FROM_FILE ? O_RDONLY
                      : O_WRONLY | O_CREAT | (r->kind == APPEND_FILE ? O_APPEND : O_TRUNC);
            int opened = open(target, flags, 0666), failed = opened < 0;
            if (opened >= 0 && opened != r->fd) {
                failed = dup2(opened, r->fd) < 0;
                int error = errno;
                close(opened);
                errno = error;
            }
            if (failed) {
                complain("sh", target, errno);
                free(target);
                return 1;
            }
        }
        free(target);
    }
    return 0;
}

// ── Les programmes ──
// Un nom sans « / » est cherché dans les dossiers de $PATH, séparés par « : »
int find_program(const char *name, char path[PATH_MAX])
{
    struct stat info;
    const char *folder = get_variable("PATH");
    if (strchr(name, '/')) {
        snprintf(path, PATH_MAX, "%s", name);
        return stat(path, &info) == 0;
    }
    while (folder && *folder && *name) {
        const char *end = strchr(folder, ':');
        size_t length = end ? (size_t)(end - folder) : strlen(folder);
        if (length + strlen(name) + 2 <= PATH_MAX) {
            memcpy(path, folder, length);
            snprintf(path + length, PATH_MAX - length, "/%s", name);
            if (stat(path, &info) == 0 && S_ISREG(info.st_mode))
                return 1;
        }
        folder = end ? end + 1 : 0;
    }
    return 0;
}

// Un fichier de texte avec des commandes dedans, qu'on peut lancer comme un programme
static int is_script(const char *path)
{
    char start[128];
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, start, sizeof(start));
    if (fd >= 0)
        close(fd);
    for (ssize_t i = 0; i < n; i++)
        if (!start[i])
            return 0;
    return n > 0;
}

__attribute__((noreturn)) static void become(char **words)
{
    char path[PATH_MAX];
    if (!find_program(words[0], path)) {
        if (strchr(words[0], '/'))
            complain("sh", words[0], ENOENT);
        else
            fprintf(stderr, "sh: %s: command not found (try help)\n", words[0]);
        exit(127);
    }
    execv(path, words);
    if (errno == ENOEXEC && is_script(path)) {
        struct list arguments = { 0 };
        char name[] = "sh";
        list_add(&arguments, name);
        list_add(&arguments, path);
        for (int i = 1; words[i]; i++)
            list_add(&arguments, words[i]);
        execv("/bin/sh", arguments.items);
    }
    complain("sh", words[0], errno);
    exit(126);
}

// NOM=valeur devant une commande ne vaut que pour elle. On rend les anciennes.
struct old_value {
    struct old_value *next;
    char *name, *value;
};

static struct old_value *assign(const struct word *w, int export)
{
    struct old_value *list = 0;
    for (; w; w = w->next) {
        size_t length = (size_t)(strchr(w->text, '=') - w->text);
        struct old_value *old = allocate(sizeof(*old));
        char *value = expand_one(w->text + length + 1);
        old->name = copy_text(w->text, length);
        const char *before = get_variable(old->name);
        old->value = before ? copy_text(before, strlen(before)) : 0;
        old->next = list;
        list = old;
        set_variable(old->name, value, export);
        free(value);
    }
    return list;
}

static void end_assign(struct old_value *old, int put_back)
{
    while (old) {
        struct old_value *next = old->next;
        if (put_back && old->value)
            set_variable(old->name, old->value, 0);
        else if (put_back)
            unset_variable(old->name);
        free(old->name);
        free(old->value);
        free(old);
        old = next;
    }
}

// Chez un enfant : fait tout ce que dit ce nœud, et se termine
__attribute__((noreturn)) static void run_child(const struct node *n)
{
    interactive = 0;
    close_scripts();
    forget_saved_files();
    jobs_forget();
    traps_forget();
    loops = 0;
    if (n->kind != SIMPLE)
        exit(run(n));

    struct list words = { 0 };
    expand_words(n->words, &words);
    if (redirect(n->redirects, 0))
        exit(1);
    assign(n->assignments, 1);
    if (!words.count)
        exit(0);
    builtin *b = find_builtin(words.items[0]);
    if (b)
        exit(b(words.items));
    become(words.items);
}

// Lance chaque nœud de la liste, la sortie de l'un reliée à l'entrée du suivant
static int launch(const struct node *first, const char *source, int background)
{
    int count = 0, input = -1, failed = 0, i = 0;
    for (const struct node *n = first; n; n = n->next)
        count++;
    struct job *j = job_create(count, source);
    for (const struct node *n = first; n && !failed; n = n->next, i++) {
        int fds[2] = { -1, -1 };
        pid_t pid = n->next && pipe(fds) < 0 ? -1 : fork();
        if (pid == 0) {
            if (interactive) {
                setpgid(0, j->group);
                if (!background)
                    tcsetpgrp(0, getpgrp());
                signal(SIGINT, SIG_DFL);
                signal(SIGTSTP, SIG_DFL);
                signal(SIGTTIN, SIG_DFL);
            } else if (background) {    // même groupe que le script, donc à protéger
                signal(SIGINT, SIG_IGN);
                int fd = open("/dev/null", O_RDONLY);
                dup2(fd, 0);
                close(fd);
            }
            if (input >= 0) {
                dup2(input, 0);
                close(input);
            }
            if (fds[1] >= 0) {
                dup2(fds[1], 1);
                close(fds[0]);
                close(fds[1]);
            }
            run_child(n);
        }
        // Le shell doit fermer ses bouts : sinon, un lecteur attendrait toujours
        if (input >= 0)
            close(input);
        if (fds[1] >= 0)
            close(fds[1]);
        input = fds[0];
        if (pid < 0) {
            complain("sh", source ? source : "", errno);
            failed = 1;
            break;
        }
        // L'enfant fait pareil : on ne sait pas lequel des deux passe le premier
        if (interactive) {
            if (!j->group)
                j->group = pid;
            setpgid(pid, j->group);
        }
        job_add(j, pid);
    }
    if (input >= 0)
        close(input);
    if (!background) {
        int code = job_wait(j);
        return failed ? 1 : code;
    }
    job_background(j);
    last_background = j->last_pid;
    if (interactive && j->count)
        printf("[%d] %d\n", j->number, j->last_pid);
    return failed;
}

// ── L'arbre ──
static int run_simple(const struct node *n, const char *source)
{
    struct list words = { 0 };
    expand_words(n->words, &words);
    builtin *b = words.count ? find_builtin(words.items[0]) : 0;
    int code;
    if (words.count && !b) {
        list_free(&words);
        return launch(n, source, 0);
    }
    struct saved *mark = saved_files;
    code = redirect(n->redirects, 1);
    if (!code) {
        struct old_value *old = assign(n->assignments, 0);
        if (b)
            code = b(words.items);
        end_assign(old, b != 0);        // sans commande, elles restent
    }
    restore(mark);
    list_free(&words);
    return code;
}

// Le shell ignore Ctrl+C. Une boucle qui ne lance aucun programme doit donc regarder.
static int leave_loop(void)
{
    if (interactive && ctrl_c_pressed())
        interrupted = 1;
    if (interrupted)
        return 1;
    if (!to_leave)
        return 0;
    to_leave--;
    if (to_leave || !to_continue)
        return 1;
    to_continue = 0;                    // continue : passer au tour suivant
    return 0;
}

static int run_loop(const struct node *n)
{
    int code = 0;
    loops++;
    if (n->kind == FOR) {
        struct list words = { 0 };
        expand_words(n->words, &words);
        for (int i = 0; i < words.count; i++) {
            set_variable(n->name, words.items[i], 0);
            code = run(n->b);
            if (leave_loop())
                break;
        }
        list_free(&words);
    } else
        for (;;) {
            int failed = run(n->a) != 0;
            if (!stop() && failed == (n->kind == WHILE))
                break;
            if (!stop())
                code = run(n->b);
            if (leave_loop())
                break;
        }
    loops--;
    return interrupted ? last_code : code;
}

static int run_compound(const struct node *n)
{
    struct saved *mark = saved_files;
    int code = redirect(n->redirects, 1);
    if (!code && n->kind == IF) {
        int condition = run(n->a);
        if (stop())
            code = last_code;
        else if (condition == 0)
            code = run(n->b);
        else if (n->c)
            code = run(n->c);
    } else if (!code)
        code = run_loop(n);
    restore(mark);
    return code;
}

int run(const struct node *n)
{
    const char *source = n->source;
    int code = 0;
    switch (n->kind) {
    case SIMPLE:
        code = run_simple(n, source);
        break;
    case PIPELINE:
        code = launch(n->a, source, 0);
        break;
    case AND:
    case OR:
        code = run(n->a);
        if (!stop() && (code == 0) == (n->kind == AND))
            code = run(n->b);
        break;
    case NOT:
        code = run(n->a);
        if (!stop())
            code = !code;
        break;
    case SEQUENCE:
        for (; n && !stop(); n = n->b)
            code = run(n->a);
        break;
    case BACKGROUND:                    // un tube seul n'a pas besoin d'un shell de plus
        code = launch(n->a->kind == PIPELINE ? n->a->a : n->a, source, 1);
        break;
    case IF: case WHILE: case UNTIL: case FOR:
        code = run_compound(n);
        break;
    }
    last_code = code;
    traps_run();                        // sans toucher à last_code
    return code;
}
