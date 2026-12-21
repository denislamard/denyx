// sh : les commandes lancées, au premier plan, en arrière-plan ou suspendues
//
// Une commande comme « ls | wc » est un « job » : plusieurs processus dans un même
// groupe. Le shell donne le clavier au groupe qu'il attend, puis le reprend. Dans un
// script, tout reste dans le groupe du script : Ctrl+C l'arrête en entier.
#include "sh.h"

static struct job *jobs;                // la plus récente d'abord
int last_background;

int status_code(int status)
{
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

struct job *job_create(int count, const char *source)
{
    struct job *j = allocate(sizeof(*j));
    j->pids = allocate((size_t)count * sizeof(*j->pids));
    j->source = copy_text(source ? source : "", source ? strlen(source) : 0);
    j->next = jobs;
    jobs = j;
    return j;
}

void job_add(struct job *j, int pid)
{
    j->pids[j->count++] = pid;
    j->last_pid = pid;
    j->left++;
}

static void job_remove(struct job *j)
{
    struct job **place = &jobs;
    while (*place != j)
        place = &(*place)->next;
    *place = j->next;
    free(j->pids);
    free(j->source);
    free(j);
}

void jobs_forget(void)
{
    while (jobs)
        job_remove(jobs);
}

void job_background(struct job *j)
{
    int highest = 0;
    for (const struct job *other = jobs; other; other = other->next)
        if (other->number > highest)
            highest = other->number;
    if (!j->number)
        j->number = highest + 1;
}

// ── Ce que le noyau nous apprend ──
static void note(int pid, int status)
{
    for (struct job *j = jobs; j; j = j->next)
        for (int i = 0; i < j->count; i++) {
            if (j->pids[i] != pid)
                continue;
            if (WIFSTOPPED(status)) {
                j->stopped++;
                j->stopping_signal = WSTOPSIG(status);
            } else {
                j->pids[i] = 0;
                j->left--;
                if (pid == j->last_pid)
                    j->status = status;
            }
            j->changed = !j->left || j->stopped >= j->left;
            return;
        }
}

void jobs_update(int blocking)
{
    int status, options = interactive ? WUNTRACED : 0;
    pid_t pid;
    while ((pid = waitpid(-1, &status, options | (blocking ? 0 : WNOHANG))) > 0) {
        note(pid, status);
        blocking = 0;
    }
    // Plus aucun enfant, mais un job qui en attend : ne pas boucler pour toujours
    if (pid < 0 && errno == ECHILD)
        for (struct job *j = jobs; j; j = j->next)
            j->left = 0;
}

static const char *state(const struct job *j)
{
    static char text[40];
    if (j->left)
        return !j->stopped || j->stopped < j->left ? "running" : "stopped";
    int signal = WIFSIGNALED(j->status) ? WTERMSIG(j->status) : 0;
    int code = WIFEXITED(j->status) ? WEXITSTATUS(j->status) : 0;
    if (!signal && !code)
        return "done";
    snprintf(text, sizeof(text), signal ? "signal %d" : "exit %d", signal ? signal : code);
    return text;
}

static void show(struct job *j)
{
    printf("[%d]%c %-10s %s\n", j->number, j == job_find(0) ? '+' : ' ', state(j), j->source);
    j->changed = 0;
}

// Du plus ancien au plus récent. Ceux qui sont finis sont montrés une dernière fois.
static void show_all(int only_changed)
{
    int highest = 0;
    for (const struct job *j = jobs; j; j = j->next)
        if (j->number > highest)
            highest = j->number;
    for (int n = 1; n <= highest; n++)
        for (struct job *j = jobs, *next; j; j = next) {
            next = j->next;
            if (j->number != n)
                continue;
            if (!only_changed || j->changed)
                show(j);
            if (!j->left)
                job_remove(j);
        }
}

void jobs_announce(void)
{
    show_all(1);
}

void jobs_show(void)
{
    jobs_update(0);
    show_all(0);
}

int jobs_stopped(void)
{
    int n = 0;
    for (const struct job *j = jobs; j; j = j->next)
        n += j->left && j->stopped >= j->left;
    return n;
}

// Le job par défaut est le dernier suspendu, ou sinon le dernier lancé
struct job *job_find(const char *name)
{
    long number = 0;
    if (!name || strcmp(name, "%") == 0 || strcmp(name, "%%") == 0 || strcmp(name, "%+") == 0) {
        struct job *last = 0;
        for (struct job *j = jobs; j; j = j->next) {
            if (j->number && j->left && j->stopped >= j->left)
                return j;
            if (j->number && !last)
                last = j;
        }
        return last;
    }
    int is_pid = *name != '%';
    if (!parse_number(name + !is_pid, &number) || number <= 0)
        return 0;
    for (struct job *j = jobs; j; j = j->next) {
        if (!is_pid && j->number == number)
            return j;
        for (int i = 0; is_pid && i < j->count; i++)
            if (j->pids[i] == number || j->last_pid == number)
                return j;
    }
    return 0;
}

// ── Attendre ──
int job_wait(struct job *j)
{
    if (interactive && j->left)
        tcsetpgrp(0, j->group);
    while (j->left && !(interactive && j->stopped >= j->left))
        jobs_update(1);
    if (interactive) {
        tcsetpgrp(0, getpid());
        printf("\033[?1049l");          // less ou top ont pu finir sans rendre l'écran
    }

    if (j->left) {                      // Ctrl+Z : il attendra fg ou bg
        int code = 128 + j->stopping_signal;
        job_background(j);
        show(j);
        interrupted = 1;                // et la suite de la ligne est abandonnée
        return code;
    }
    int signal = WIFSIGNALED(j->status) ? WTERMSIG(j->status) : 0;
    int code = status_code(j->status);
    if (signal == SIGINT && interactive)
        interrupted = 1;
    // Pour une faute, le noyau a déjà tout dit
    if (signal == SIGKILL || signal == SIGTERM)
        fprintf(stderr, "sh: stopped by signal %d\n", signal);
    job_remove(j);
    return code;
}

int job_continue(struct job *j, int in_foreground)
{
    j->stopped = j->changed = 0;
    if (in_foreground) {
        printf("%s\n", j->source);
        tcsetpgrp(0, j->group);           // avant de le réveiller : il lit peut-être
    } else {
        last_background = j->last_pid;
        printf("[%d]  %s &\n", j->number, j->source);
    }
    kill(-j->group, SIGCONT);
    return in_foreground ? job_wait(j) : 0;
}

int jobs_wait_all(void)
{
    for (;;) {
        int running = 0;
        jobs_update(0);
        int signal = traps_run();
        if (signal)
            return signal;
        for (const struct job *j = jobs; j; j = j->next)
            running += j->left && j->stopped < j->left;
        if (!running)
            return 0;
        // Le shell ignore Ctrl+C : c'est à lui de regarder s'il a été tapé
        if (interactive && ctrl_c_pressed()) {
            interrupted = 1;
            return 128 + SIGINT;
        }
        if (interactive)
            sleep_ms(20);
        else
            jobs_update(1);
    }
}
