// sh : les commandes du shell lui-même
//
// Elles changent son état (son dossier, ses variables, ses jobs...) : un programme
// séparé ne changerait que le sien. Quelques autres sont là pour aller plus vite.
#include "sh.h"

static int wrong_use(const char *usage)
{
    fprintf(stderr, "usage: %s\n", usage);
    return 2;
}

// ── Le shell ──
static int do_cd(char **words)
{
    const char *home = get_variable("HOME"), *old = get_variable("OLDPWD");
    const char *path = !words[1] ? (home ? home : "/")
                     : strcmp(words[1], "-") ? words[1] : old ? old : ".";
    char before[PATH_MAX], after[PATH_MAX];
    int known = getcwd(before, sizeof(before)) != 0;
    if (chdir(path) < 0)
        return complain("cd", path, errno);
    if (words[1] && strcmp(words[1], "-") == 0 && getcwd(after, sizeof(after)))
        printf("%s\n", after);
    if (known)
        set_variable("OLDPWD", before, 0);
    return 0;
}

static int do_exit(char **words)
{
    static int warned;
    long code = last_code;
    if (words[1] && !parse_number(words[1], &code))
        code = 2;
    if (interactive && jobs_stopped() && !warned++) {
        fprintf(stderr, "sh: some commands are stopped (try jobs). exit again to leave.\n");
        return 1;
    }
    last_code = (int)code;
    traps_run_exit();
    exit((int)code);
}

static int do_kernel(char **words)
{
    char line[256];
    int length = 0;
    line[0] = 0;
    for (int i = 1; words[i]; i++) {
        length += snprintf(line + length, sizeof(line) - (size_t)length,
                           i > 1 ? " %s" : "%s", words[i]);
        if (length >= (int)sizeof(line))
            return complain("kernel", "command", E2BIG);
    }
    if (!length)
        return kernel("help") < 0;
    int failed = kernel(line) < 0;
    if (failed)
        fprintf(stderr, "kernel: %s: unknown command (try: kernel help)\n", words[1]);
    return failed;
}

static int do_source(char **words)
{
    if (!words[1])
        return wrong_use("source FILE [ARGUMENT...]");
    char **old = parameters;
    int old_count = parameter_count;
    if (words[2]) {                     // sinon, il garde les nôtres
        parameters = words + 1;
        for (parameter_count = 0; words[parameter_count + 2];)
            parameter_count++;
    }
    run_file(words[1]);
    parameters = old;
    parameter_count = old_count;
    return last_code;
}

static int do_type(char **words)
{
    int result = 0;
    char path[PATH_MAX];
    for (int i = 1; words[i]; i++) {
        const char *alias = get_alias(words[i]);
        if (alias)
            printf("%s is an alias for: %s\n", words[i], alias);
        else if (is_keyword(words[i]))
            printf("%s is a word of the shell language\n", words[i]);
        else if (find_builtin(words[i]))
            printf("%s is a command of the shell itself\n", words[i]);
        else if (find_program(words[i], path))
            printf("%s is %s\n", words[i], path);
        else {
            fprintf(stderr, "type: %s: not found\n", words[i]);
            result = 1;
        }
    }
    return result;
}

// ── Les variables ──
static int do_export(char **words)
{
    if (!words[1])
        show_variables(1);
    for (int i = 1; words[i]; i++) {
        char *equal = strchr(words[i], '=');
        if (!is_name(words[i], equal ? (size_t)(equal - words[i]) : strlen(words[i])))
            return wrong_use("export NAME=value");
        if (equal) {
            *equal = 0;
            set_variable(words[i], equal + 1, 1);
        } else
            export_variable(words[i]);
    }
    return 0;
}

static int do_unset(char **words)
{
    for (int i = 1; words[i]; i++)
        unset_variable(words[i]);
    return 0;
}

static int do_set(char **words)
{
    if (words[1])
        return wrong_use("set   (to change one: NAME=value)");
    show_variables(0);
    return 0;
}

static int do_shift(char **words)
{
    (void)words;
    if (!parameter_count)
        return 1;
    parameters[1] = parameters[0];      // $0 ne bouge pas
    parameters++;
    parameter_count--;
    return 0;
}

// Octet par octet : le reste appartient au programme suivant
static int do_read(char **words)
{
    struct text line = { 0 };
    ssize_t n;
    char c;
    while ((n = read(0, &c, 1)) == 1 && c != '\n')
        text_put(&line, c);
    if (n < 0 && errno == EINTR)
        interrupted = 1;
    text_add(&line, "", 0);
    const char *s = line.s;
    for (int i = 1; words[i]; i++) {    // un mot chacun, et le reste au dernier
        while (*s == ' ' || *s == '\t')
            s++;
        size_t length = 0;
        while (s[length] && (!words[i + 1] ? 1 : s[length] != ' ' && s[length] != '\t'))
            length++;
        char *value = copy_text(s, length);
        if (is_name(words[i], strlen(words[i])))
            set_variable(words[i], value, 0);
        free(value);
        s += length;
    }
    free(line.s);
    return n != 1;
}

// ── Les alias et l'historique ──
static int do_alias(char **words)
{
    int result = 0;
    if (!words[1])
        show_aliases();
    for (int i = 1; words[i]; i++) {
        char *equal = strchr(words[i], '=');
        if (equal && equal != words[i]) {
            *equal = 0;
            set_alias(words[i], equal + 1);
        } else if (get_alias(words[i]))
            printf("alias %s='%s'\n", words[i], get_alias(words[i]));
        else {
            fprintf(stderr, "alias: %s: not found\n", words[i]);
            result = 1;
        }
    }
    return result;
}

static int do_unalias(char **words)
{
    for (int i = 1; words[i]; i++)
        set_alias(words[i], 0);
    return 0;
}

static int do_history(char **words)
{
    if (!words[1])
        return history_show();
    if (strcmp(words[1], "-c"))
        return wrong_use("history [-c]   (-c: forget everything)");
    history_clear();
    return 0;
}

// ── Les jobs ──
static int do_jobs(char **words)
{
    (void)words;
    jobs_show();
    return 0;
}

static int resume(char **words, int in_foreground)
{
    if (!interactive) {
        fprintf(stderr, "%s: only with a keyboard\n", words[0]);
        return 1;
    }
    jobs_update(0);
    struct job *j = job_find(words[1]);
    if (!j || !j->left || !j->number) {
        fprintf(stderr, "%s: %s: no such job\n", words[0], words[1] ? words[1] : "current");
        return 1;
    }
    return job_continue(j, in_foreground);
}

static int do_fg(char **words) { return resume(words, 1); }
static int do_bg(char **words) { return resume(words, 0); }

static int do_wait(char **words)
{
    int code = 0;
    if (!words[1])
        return jobs_wait_all();
    for (int i = 1; words[i]; i++) {
        struct job *j = job_find(words[i]);
        if (!j) {
            fprintf(stderr, "wait: %s: no such job\n", words[i]);
            code = 127;
            continue;
        }
        while (j->left && j->stopped < j->left) {
            jobs_update(!interactive);
            if ((code = traps_run()))
                return code;
            if (interactive && ctrl_c_pressed()) {
                interrupted = 1;
                return 128 + SIGINT;
            }
            if (interactive && j->left)
                sleep_ms(20);
        }
        code = j->left ? 128 + j->stopping_signal : status_code(j->status);
    }
    return code;
}

// /bin/kill existe aussi, mais seul le shell connaît les numéros %1, %2...
static int do_kill(char **words)
{
    long pid;
    int number = SIGTERM, i = 1, result = 0;
    if (words[1] && strcmp(words[1], "-l") == 0) {
        for (; i < NSIG; i++)
            if (signal_name(i))
                printf("%2d %s\n", i, signal_name(i));
        return 0;
    }
    if (words[1] && words[1][0] == '-' && words[2]) {
        if ((number = signal_number(words[1] + 1)) < 0)
            return wrong_use("kill [-SIGNAL] PID or %JOB...   or   kill -l");
        i = 2;
    }
    if (!words[i])
        return wrong_use("kill [-SIGNAL] PID or %JOB...   or   kill -l");
    for (; words[i]; i++) {
        int error = ESRCH;              // 0 : réussi
        if (words[i][0] == '%') {
            struct job *j = job_find(words[i]);
            for (int k = 0; j && k < j->count; k++)
                if (j->pids[k])
                    error = kill(j->group ? -j->group : j->pids[k], number) < 0 ? errno : 0;
            if (j && number == SIGCONT)
                j->stopped = 0;
        } else if (!parse_number(words[i], &pid))
            error = EINVAL;
        else
            error = kill((pid_t)pid, number) < 0 ? errno : 0;
        if (error)
            result = complain("kill", words[i], error);
    }
    return result;
}

// ── Les conditions et les boucles ──
static int do_true(char **words) { (void)words; return 0; }
static int do_false(char **words) { (void)words; return 1; }

static int leave(char **words)
{
    long n = 1;
    if (!loops) {
        fprintf(stderr, "%s: not in a loop\n", words[0]);
        return 1;
    }
    if (words[1] && (!parse_number(words[1], &n) || n < 1))
        return wrong_use("break [N]   or   continue [N]");
    to_leave = n < loops ? (int)n : loops;
    to_continue = words[0][0] == 'c';
    return 0;
}

static int do_umask(char **words)
{
    mode_t mask = 0;
    const char *c = words[1];
    if (!c) {
        umask(mask = umask(0));
        printf("%u%u%u\n", mask >> 6, mask >> 3 & 7, mask & 7);
        return 0;
    }
    for (; *c >= '0' && *c <= '7' && mask < 01000; c++)
        mask = mask * 8 + (unsigned)(*c - '0');
    if (*c || c == words[1] || mask > 0777)
        return wrong_use("umask [022]");
    umask(mask);
    return 0;
}

static int do_test(char **words)
{
    int count = 0;
    while (words[count + 1])
        count++;
    if (words[0][0] == '[' && (!count || strcmp(words[count--], "]")))
        return wrong_use("[ CONDITION ]   (with the spaces)");
    int answer = condition(count, words + 1);
    if (answer < 0)
        return wrong_use(CONDITION_HELP);
    return !answer;
}

// ── La liste ──
static int do_help(char **words);

static const struct {
    const char *name, *text;            // sans texte : pas dans help
    builtin *run;
} builtins[] = {
    { "help",     "shows this list", do_help },
    { "cd",       "changes the current directory: cd /bin, cd -, cd (home)", do_cd },
    { "exit",     "ends the shell (init starts another one)", do_exit },
    { "type",     "says what a command is: type ls", do_type },
    { "source",   "runs the commands of a file in this shell", do_source },
    { ".",        0, do_source },
    { "kernel",   "asks the kernel itself: kernel usb, kernel help", do_kernel },
    { "set",      "shows the variables; NAME=value changes one, $NAME reads it", do_set },
    { "export",   "gives a variable to the programs: export NAME=value", do_export },
    { "unset",    "forgets a variable", do_unset },
    { "read",     "reads a line into variables: read NAME", do_read },
    { "shift",    "drops $1: $2 becomes $1", do_shift },
    { "alias",    "names a command: alias l='ls /bin'", do_alias },
    { "unalias",  "forgets an alias", do_unalias },
    { "history",  "shows the previous commands (-c forgets them)", do_history },
    { "jobs",     "shows the commands stopped or in the background", do_jobs },
    { "fg",       "brings one back to the keyboard: fg %1", do_fg },
    { "bg",       "lets a stopped one run in the background: bg %1", do_bg },
    { "wait",     "waits for the end of those in the background", do_wait },
    { "kill",     "ends a process or a job: kill 12, kill %1, kill -9 12, kill -l", do_kill },
    { "trap",     "runs commands when a signal comes: trap 'echo bye' EXIT", do_trap },
    { "umask",    "shows or changes the rights that new files never get: umask 077", do_umask },
    { "test",     "checks something: test -f FILE, or [ $A = yes ]", do_test },
    { "[",        0, do_test },
    { "true",     "succeeds", do_true },
    { ":",        0, do_true },
    { "false",    "fails", do_false },
    { "break",    "leaves a loop", leave },
    { "continue", "goes to the next turn of a loop", leave },
};
#define BUILTIN_COUNT (int)(sizeof(builtins) / sizeof(builtins[0]))

static int do_help(char **words)
{
    (void)words;
    for (int i = 0; i < BUILTIN_COUNT; i++)
        if (builtins[i].text)
            printf("  %-9s %s\n", builtins[i].name, builtins[i].text);
    printf("\nPrograms in /bin:\n ");
    struct list names = { 0 };
    DIR *d = opendir("/bin");
    struct dirent *e;
    while (d && (e = readdir(d)))
        list_add(&names, copy_text(e->d_name, strlen(e->d_name)));
    if (d)
        closedir(d);
    list_sort(&names);
    for (int i = 0; i < names.count; i++)
        printf(" %s", names.items[i]);
    list_free(&names);
    printf("\n\n"
           "a | b       gives the output of a to b     a ; b    one after the other\n"
           "a && b      b only if a succeeds           a || b   b only if a fails\n"
           "a > file    writes to a file (>> adds, < reads, 2> errors, 2>&1 both)\n"
           "a &         without waiting                *.txt    all these files\n"
           "if a; then b; else c; fi          while a; do b; done\n"
           "for f in *; do echo $f; done      (these may take several lines)\n"
           "Keys: arrows, Tab completes, Ctrl+C ends, Ctrl+Z stops, Ctrl+L clears\n");
    return 0;
}

builtin *find_builtin(const char *name)
{
    for (int i = 0; i < BUILTIN_COUNT; i++)
        if (strcmp(name, builtins[i].name) == 0)
            return builtins[i].run;
    return 0;
}

void list_builtins(struct list *out, const char *start)
{
    for (int i = 0; i < BUILTIN_COUNT; i++)
        if (strncmp(builtins[i].name, start, strlen(start)) == 0)
            list_add(out, copy_text(builtins[i].name, strlen(builtins[i].name)));
}
