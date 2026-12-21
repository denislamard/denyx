// top : les processus qui travaillent le plus, la mémoire et les processeurs
//
// Tout vient de /proc. Le noyau y donne des temps depuis le démarrage : on les relit
// régulièrement, et la différence dit ce qui s'est passé entre-temps.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <denyx/screen.h>
#include <denyx/system.h>
#include <denyx/text.h>

#define WAITED (-2)                     // pas de touche : le délai est passé

#define MAX_PROCESSES 256
#define MAX_CPUS      256

struct process {
    long pid, time, memory;             // centièmes de seconde, Ko
    long share;                         // dixièmes de % d'un processeur
    char state[12], name[32];
};

static struct process processes[MAX_PROCESSES];
static int count, running;
static struct { long busy, idle, share; } cpus[MAX_CPUS];
static int cpu_count;
static long memory_left, memory_total, now;             // Ko, centièmes de seconde
static long delay = 2;
static int by_memory;
static long selected;                   // le pid de la ligne choisie
static int first;                       // la première ligne montrée

// ── Lire /proc ──
static char text[32768];

static int read_file(const char *path)
{
    int file = open(path, O_RDONLY);
    ssize_t n = file < 0 ? -1 : read(file, text, sizeof(text) - 1);
    int error = errno;
    if (file >= 0)
        close(file);
    text[n > 0 ? n : 0] = 0;
    return n < 0 ? complain("top", path, error) : 0;
}

// Le mot suivant de la ligne, vide à la fin. Les points sont sautés : 1.25 devient 125.
static void word(const char **s, char *to, size_t size)
{
    size_t n = 0;
    while (**s == ' ')
        ++*s;
    for (; **s && **s != ' ' && **s != '\n'; ++*s)
        if (n + 1 < size && **s != '.')
            to[n++] = **s;
    to[n] = 0;
}

static long number(const char **s)
{
    char digits[24];
    long value = 0;
    word(s, digits, sizeof(digits));
    parse_number(digits, &value);
    return value;
}

static const char *next_line(const char *s)
{
    s = strchr(s, '\n');
    return s && s[1] ? s + 1 : 0;
}

static int compare(const char *a, const char *b)
{
    const struct process *p = (const void *)a, *q = (const void *)b;
    if (by_memory && p->memory != q->memory)
        return p->memory > q->memory ? -1 : 1;
    if (p->share != q->share)
        return p->share > q->share ? -1 : 1;
    if (p->time != q->time)
        return p->time > q->time ? -1 : 1;
    return p->pid < q->pid ? -1 : 1;
}

static int measure(void)
{
    static struct process old[MAX_PROCESSES], sorted[MAX_PROCESSES];
    const char *s, *pointers[MAX_PROCESSES];
    char skipped[24];
    long before = now;
    int old_count = count;
    memcpy(old, processes, sizeof(old));

    if (read_file("/proc/uptime"))
        return 1;
    s = text;
    now = number(&s);
    long elapsed = now > before ? now - before : 1;

    if (read_file("/proc/stat"))
        return 1;
    cpu_count = 0;                      // cpu0 busy 12 idle 345
    for (s = text; s && *s && cpu_count < MAX_CPUS; s = next_line(s), cpu_count++) {
        word(&s, skipped, sizeof(skipped));
        word(&s, skipped, sizeof(skipped));
        long busy = number(&s);
        word(&s, skipped, sizeof(skipped));
        long idle = number(&s), b = busy - cpus[cpu_count].busy, i = idle - cpus[cpu_count].idle;
        cpus[cpu_count].share = b + i > 0 ? b * 100 / (b + i) : 0;
        cpus[cpu_count].busy = busy;
        cpus[cpu_count].idle = idle;
    }

    if (read_file("/proc/meminfo"))
        return 1;
    s = text;                           // MemFree: 12 kB, puis MemTotal
    word(&s, skipped, sizeof(skipped));
    memory_left = number(&s);
    if ((s = next_line(text))) {
        word(&s, skipped, sizeof(skipped));
        memory_total = number(&s);
    }

    if (read_file("/proc/processes"))
        return 1;
    count = running = 0;
    for (s = next_line(text); s && count < MAX_PROCESSES; s = next_line(s), count++) {
        struct process *p = &processes[count];
        p->pid = number(&s);
        number(&s);                     // son parent, son utilisateur, sa console
        number(&s);
        number(&s);
        word(&s, p->state, sizeof(p->state));
        p->time = number(&s);
        p->memory = number(&s);
        word(&s, p->name, sizeof(p->name));
        running += strcmp(p->state, "running") == 0;
        p->share = 0;
        for (int i = 0; i < old_count; i++)
            if (old[i].pid == p->pid && p->time > old[i].time)
                p->share = (p->time - old[i].time) * 1000 / elapsed;
        if (p->share > 1000)            // l'uptime est arrondi
            p->share = 1000;
    }
    memcpy(sorted, processes, sizeof(sorted));
    for (int i = 0; i < count; i++)
        pointers[i] = (const char *)&sorted[i];
    if (sort(pointers, (size_t)count, compare))
        for (int i = 0; i < count; i++)
            processes[i] = *(const struct process *)(const void *)pointers[i];
    return 0;
}

// ── Afficher ──
static void show_bar(const char *title, long percent, const char *after)
{
    screen_print("  %-7s[", title);
    screen_style(percent >= 80 ? STYLE_RED : percent >= 40 ? STYLE_YELLOW : STYLE_GREEN);
    for (int i = 0; i < 20; i++)
        screen_print("%s", i * 5 < percent ? "|" : " ");
    screen_style(STYLE_NORMAL);
    screen_print("] %3ld%%%s", percent, after);
}

static int selected_index(void)
{
    for (int i = 0; i < count; i++)
        if (processes[i].pid == selected)
            return i;
    return -1;
}

static void describe(const struct process *p, char *line, size_t size)
{
    char memory[24];
    size_text(memory, sizeof(memory), (uint64_t)p->memory * 1024);
    snprintf(line, size, "%6ld  %-8s  %4ld.%ld  %5ld:%02ld.%02ld  %9s  %s", p->pid, p->state,
             p->share / 10, p->share % 10, p->time / 6000, p->time / 100 % 60, p->time % 100,
             memory, p->name);
}

static const char title[] = "   PID  STATE       %CPU         TIME     MEMORY  NAME";

static void show(const char *message)
{
    char line[200], used[24], total[24];
    int at = 0, per_row = screen_columns / 37;
    time_t seconds = time(0);
    struct tm *d = localtime(&seconds);
    screen_row(at++);
    screen_style(STYLE_BAR);
    screen_print(" %02d:%02d:%02d   up %ld:%02ld:%02ld   %d processes, %d running", d->tm_hour,
                 d->tm_min, d->tm_sec, now / 360000, now / 6000 % 60, now / 100 % 60, count, running);
    screen_fill();
    // Avec beaucoup de processeurs, garder la place de quelques processus
    for (int i = 0; i < cpu_count && at + 8 < screen_rows; i++) {
        if (i % (per_row ? per_row : 1) == 0)
            screen_row(at++);
        snprintf(line, sizeof(line), "CPU %d", i);
        show_bar(line, cpus[i].share, "");
    }
    screen_row(at++);
    size_text(used, sizeof(used), (uint64_t)(memory_total - memory_left) * 1024);
    size_text(total, sizeof(total), (uint64_t)memory_total * 1024);
    snprintf(line, sizeof(line), "   %s of %s", used, total);
    show_bar("Memory", memory_total ? (memory_total - memory_left) * 100 / memory_total : 0, line);
    screen_row(at++);
    screen_row(at++);
    screen_style(STYLE_BAR);
    screen_print("%s", title);
    screen_fill();

    int height = screen_rows - 1 - at, chosen = selected_index();
    if (chosen >= 0 && chosen < first)
        first = chosen;
    if (chosen >= first + height)
        first = chosen - height + 1;
    if (first > count - height)
        first = count > height ? count - height : 0;
    for (int i = first; at < screen_rows - 1; i++, at++) {
        screen_row(at);
        if (i >= count)
            continue;
        if (i == chosen)
            screen_style(STYLE_BAR);
        else if (processes[i].share)
            screen_style(STYLE_GREEN);
        describe(&processes[i], line, sizeof(line));
        screen_print("%s", line);
        if (i == chosen)
            screen_fill();
    }
    screen_row(at);
    screen_style(message ? STYLE_YELLOW : STYLE_GRAY);
    screen_print(" %s", message ? message : by_memory
                 ? "q quit   arrows choose   k end the chosen one   c sort by CPU"
                 : "q quit   arrows choose   k end the chosen one   m sort by memory");
    screen_show(-1, 0);
}

static const char *end_selected(void)
{
    static char line[100];
    char answer[4];
    int i = selected_index();
    if (i < 0)
        return "Choose a process first, with the arrows";
    snprintf(line, sizeof(line), " End %s (%ld)? y or n:", processes[i].name, selected);
    if (!screen_ask(line, answer, sizeof(answer)) || (answer[0] != 'y' && answer[0] != 'Y'))
        return 0;
    int failed = kill((pid_t)selected, SIGTERM) < 0;
    snprintf(line, sizeof(line), "%s: %s", processes[i].name,
             failed ? strerror(errno) : "asked to end");
    return line;
}

static void move(int step)
{
    int i = selected_index() + step;
    if (i >= 0 && i < count)
        selected = processes[i].pid;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "d:")) != -1)
        if (option != 'd' || !parse_number(optarg, &delay) || delay < 1 || delay > 3600) {
            fprintf(stderr, "usage: top [-d SECONDS]\n");
            return 2;
        }
    if (measure())
        return 1;
    if (screen_open() < 0) {                // top | head : une seule fois, sans écran
        sleep_ms(500);
        if (measure())
            return 1;
        printf("%s\n", title);
        for (int i = 0; i < count; i++) {
            char line[200];
            describe(&processes[i], line, sizeof(line));
            printf("%s\n", line);
        }
        return 0;
    }
    int key = WAITED;
    if (screen_key(300) >= 0)           // deux mesures avant de montrer quelque chose
        key = 0;
    const char *message = 0;
    for (;;) {
        // Une touche ne relance pas la mesure : sur un temps très court, elle serait fausse
        if (key == WAITED && measure()) {
            screen_close();
            return 1;
        }
        show(message);
        key = screen_key(delay * 1000);
        if (key < 0 && errno == ETIMEDOUT)
            key = WAITED;
        else
            message = 0;
        switch (key) {
        case 'q': case 'Q': case KEY_ESCAPE:
            screen_close();
            return 0;
        case 'c': case 'm':
            by_memory = key == 'm';
            key = WAITED;
            break;
        case 'k':
            message = end_selected();
            break;
        case KEY_UP:
            move(-1);
            break;
        case KEY_DOWN:
            move(1);
            break;
        default:
            if (key < 0 && key != WAITED) {
                screen_close();
                return 1;
            }
        }
    }
}
