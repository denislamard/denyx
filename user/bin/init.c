// init : le premier programme, processus 1
//
// Il lance les services de /etc/init.conf et relance ceux qui s'arrêtent. Il est
// aussi le parent des orphelins : quand un programme se termine avant ses enfants,
// le noyau les lui confie, et il lit leur résultat à leur fin.
//
// Dix fois par seconde, il regarde quels enfants sont finis, puis si la commande
// « service » lui a laissé une demande dans /run/requests. Il n'écoute que root et les
// membres du groupe admin. Il tient la liste des services à jour dans /run/services.
//
// Quand le service de la première console est arrêté, init arrête tous les autres et se
// termine, ce qui donne la main à la console de secours du noyau.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

#define MAX_SERVICES 32
#define MAX_WORDS    16
#define STEP_MS      100
#define SECOND       (1000 / STEP_MS)   // en tours de boucle
#define MAX_FAILURES 5                  // d'affilée, avant d'abandonner
#define LOG_LIMIT    65536              // les journaux sont en mémoire

#define MAX_CONSOLES 6

enum mode { CONSOLE, ALWAYS, ONCE };
static const char *const mode_names[] = { "console", "always", "once" };

enum state { STOPPED, RUNNING, STOPPING, WAITING, FINISHED, FAILED };
static const char *const state_names[] = { "stopped", "running", "stopping", "waiting",
                                           "finished", "failed" };

static struct service {
    char *name;
    enum mode mode;
    int console;                        // son numéro, pour ce mode
    char *words[MAX_WORDS + 1];         // la commande, terminée par 0 comme argv
    enum state state;
    int pid;
    long since;                         // tour du dernier changement d'état
    int failures, starts;
    int start_again;                    // dès qu'il sera arrêté (restart)
} services[MAX_SERVICES];
static int count;
static long now;                        // numéro du tour
static long last_action;                // POWER_... demandé par reboot ou poweroff
static int changed = 1;                 // /run/services est à réécrire

// ── La configuration ──
static struct service *find(const char *name)
{
    for (int i = 0; i < count; i++)
        if (strcmp(services[i].name, name) == 0)
            return &services[i];
    return 0;
}

static struct service *find_console(int number)
{
    for (int i = 0; i < count; i++)
        if (services[i].mode == CONSOLE && services[i].console == number)
            return &services[i];
    return 0;
}

// Découpe la ligne sur place. Renvoie ce qui ne va pas, ou 0.
static const char *parse_line(char *line)
{
    char *words[MAX_WORDS + 2];
    int n = 0;
    for (char *c = line; *c;) {
        while (*c == ' ' || *c == '\t')
            *c++ = 0;
        if (!*c || *c == '#') {
            *c = 0;
            break;
        }
        if (n == MAX_WORDS + 2)
            return "too many words";
        words[n++] = c;
        while (*c && *c != ' ' && *c != '\t')
            c++;
    }
    if (n == 0)
        return 0;
    if (n < 3)
        return "expected: NAME MODE COMMAND";
    if (count == MAX_SERVICES)
        return "too many services";
    struct service s = { .name = words[0], .mode = CONSOLE };
    if (strncmp(words[1], "console", 7) == 0) {         // console, console2...
        const char *number = words[1] + 7;
        s.console = !*number ? 1 : number[1] ? 0 : *number - '0';
    }
    if (s.console < 1 || s.console > MAX_CONSOLES) {
        s.console = 0;
        while (++s.mode <= ONCE && strcmp(words[1], mode_names[s.mode]))
            ;
    }
    if (s.mode > ONCE)
        return "the mode is console, console2 to console6, always or once";
    if (strlen(s.name) > 20 || strchr(s.name, '/') || s.name[0] == '.')
        return "bad name";              // ce sera aussi celui de son journal
    if (find(s.name))
        return "this name is already used";
    if (s.mode == CONSOLE && find_console(s.console))
        return "there is already a service on this console";
    for (int i = 2; i < n; i++)
        s.words[i - 2] = words[i];
    services[count++] = s;
    return 0;
}

static void read_configuration(const char *path)
{
    static char text[16384];            // les noms et les mots restent dedans
    int fd = open(path, O_RDONLY);
    ssize_t length = 0, n = fd;
    while (fd >= 0 && length < (long)sizeof(text) - 1
           && (n = read(fd, text + length, sizeof(text) - 1 - (size_t)length)) > 0)
        length += n;
    if (fd >= 0)
        close(fd);
    if (n < 0)
        complain("init", path, errno);
    if (length == sizeof(text) - 1)
        fprintf(stderr, "init: %s: too long, the end is ignored\n", path);
    int number = 1;
    for (char *line = text, *next; line; line = next, number++) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        const char *problem = parse_line(line);
        if (problem)
            fprintf(stderr, "init: %s, line %d: %s\n", path, number, problem);
    }
    if (!find_console(1) && count < MAX_SERVICES) {
        fprintf(stderr, "init: no console service, starting /bin/login\n");
        services[count++] = (struct service){ .name = "(shell)", .mode = CONSOLE,
                                              .console = 1, .words = { "/bin/login" } };
    }
}

// ── Lancer et arrêter ──
static void set_state(struct service *s, enum state state)
{
    s->state = state;
    s->since = now;
    changed = 1;
}

static void log_path(const struct service *s, char path[PATH_MAX])
{
    snprintf(path, PATH_MAX, "/run/log/%s", s->name);
}

static void start(struct service *s)
{
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);                  // son groupe : lui et ce qu'il lancera
        if (s->mode == CONSOLE) {
            use_console(s->console);
            tcsetpgrp(0, getpid());
        }
        if (s->mode != CONSOLE) {       // ni clavier, ni écran
            char path[PATH_MAX];
            log_path(s, path);
            int in = open("/dev/null", O_RDONLY);
            int out = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
            dup2(in, 0);
            dup2(out < 0 ? in : out, 1);
            dup2(1, 2);
            close(in);
            close(out);
        }
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        execv(s->words[0], s->words);
        complain("init", s->words[0], errno);
        _exit(127);
    }
    s->start_again = 0;
    if (pid < 0) {
        s->failures++;
        complain("init", s->name, errno);
        set_state(s, WAITING);
        return;
    }
    setpgid(pid, 0);                    // ici aussi : on ne sait pas qui passe d'abord
    s->pid = pid;
    s->starts++;
    set_state(s, RUNNING);
}

static void stop(struct service *s)
{
    if (s->state == RUNNING) {
        kill(-s->pid, SIGTERM);
        set_state(s, STOPPING);
    } else if (s->state != STOPPING)
        set_state(s, STOPPED);
}

// Un enfant est fini. S'il n'est pas un service, c'était un orphelin.
static void on_exit(int pid, int status)
{
    struct service *s = services;
    while (s < services + count && s->pid != pid)
        s++;
    if (s == services + count)
        return;
    s->pid = 0;
    int short_life = now - s->since < SECOND;
    if (s->state == STOPPING) {
        set_state(s, STOPPED);
        if (s->start_again)
            start(s);
    } else if (s->mode == ONCE) {
        set_state(s, status ? FAILED : FINISHED);
    } else if (short_life && status) {
        // Sans doute mal configuré : ne pas le relancer sans fin
        if (++s->failures >= MAX_FAILURES) {
            fprintf(stderr, "init: %s fails at once, giving up\n", s->name);
            set_state(s, FAILED);
        } else
            set_state(s, WAITING);
    } else {
        s->failures = 0;
        if (short_life && s->mode != CONSOLE)
            set_state(s, WAITING);      // une fois par seconde au plus
        else
            start(s);
    }
}

// Ce qui ne dépend que du temps
static void check(struct service *s)
{
    if (s->state == WAITING && now - s->since >= SECOND)
        start(s);
    if (s->state == STOPPING && now - s->since == 2 * SECOND)
        kill(-s->pid, SIGKILL);         // il n'a pas voulu s'arrêter
    if (s->mode != CONSOLE && now % (10 * SECOND) == 0) {
        char path[PATH_MAX];
        struct stat info;
        log_path(s, path);
        if (stat(path, &info) == 0 && info.st_size > LOG_LIMIT)
            truncate(path, 0);
    }
}

// ── Parler avec la commande « service » ──
static void write_list(void)
{
    FILE *f = fopen("/run/services", "w");
    if (!f)
        return;
    fprintf(f, "%-20s %-8s %5s  %6s  %-8s  %s\n", "NAME", "STATE", "PID", "STARTS",
            "MODE", "COMMAND");
    for (int i = 0; i < count; i++) {
        const struct service *s = &services[i];
        char mode[16];
        snprintf(mode, sizeof(mode), s->console > 1 ? "%s%d" : "%s", mode_names[s->mode],
                 s->console);
        fprintf(f, "%-20s %-8s %5d  %6d  %-8s ", s->name, state_names[s->state], s->pid,
                s->starts, mode);
        for (int w = 0; s->words[w]; w++)
            fprintf(f, " %s", s->words[w]);
        fprintf(f, "\n");
    }
    fclose(f);
    changed = 0;
}

static void obey(char *text)            // « stop shell »
{
    char *name = strchr(text, ' ');
    if (!name)
        return;
    *name++ = 0;
    if (strcmp(text, "reboot") == 0 || strcmp(text, "poweroff") == 0) {
        last_action = text[0] == 'r' ? POWER_REBOOT : POWER_OFF;
        stop(find_console(1));          // la suite est à la fin de main
        return;
    }
    struct service *s = find(name);
    if (!s)
        return;
    int restart = strcmp(text, "restart") == 0;
    if (restart || strcmp(text, "stop") == 0) {
        s->start_again = restart;
        stop(s);
    }
    if (restart || strcmp(text, "start") == 0) {
        s->failures = 0;
        if (s->state == STOPPING)
            s->start_again = 1;
        else if (s->state != RUNNING)
            start(s);
    }
}

static void read_request(const char *path)
{
    char text[128];
    struct stat info;
    if (stat(path, &info) < 0)
        return;
    int fd = S_ISREG(info.st_mode) && info.st_mode & 07777 ? open(path, O_RDONLY) : -1;
    ssize_t n = fd < 0 ? 0 : read(fd, text, sizeof(text) - 1);
    if (fd >= 0)
        close(fd);
    text[n > 0 ? n : 0] = 0;
    char *end = strchr(text, '\n');
    if (end) {
        *end = 0;
        // Le propriétaire dit qui demande : personne ne peut créer un fichier pour un autre
        if (info.st_uid && !user_in_group(info.st_uid, "admin")) {
            chmod(path, 0);             // non : c'est le demandeur qui l'effacera
            return;
        }
        obey(text);
        write_list();                   // avant d'effacer : « service » attend cela
    } else if (time(0) - info.st_ctime < 2)
        return;                         // sans doute en train d'être écrite
    if (unlink(path) < 0)
        rmdir(path);
}

static void read_requests(void)
{
    char path[PATH_MAX];
    DIR *d = opendir("/run/requests");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        snprintf(path, sizeof(path), "/run/requests/%s", e->d_name);
        read_request(path);
    }
    if (d)
        closedir(d);
}

// Les programmes savent ainsi à quelle heure on est ici : voir localtime dans la libc
static void set_time_zone(void)
{
    char zone[32];
    int fd = open("/etc/timezone", O_RDONLY);
    ssize_t n = fd < 0 ? 0 : read(fd, zone, sizeof(zone) - 1);
    if (fd >= 0)
        close(fd);
    zone[n > 0 ? n : 0] = 0;
    char *end = strchr(zone, '\n');
    if (end)
        *end = 0;
    if (zone[0])
        setenv("TZ", zone, 1);
}

int main(int argc, char **argv)
{
    int status;
    pid_t pid;
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    if (getppid() != 0) {
        fprintf(stderr, "init: only the kernel can start me\n");
        return 1;
    }
    setenv("PATH", "/bin", 1);          // pour tous les programmes
    setenv("HOME", "/root", 1);
    set_time_zone();
    mkdir("/run", 0755);
    mkdir("/run/log", 0755);
    mkdir("/run/requests", 0733);       // chacun y écrit, mais ne voit pas les autres
    chmod("/run/requests", S_ISVTX | 0733);
    read_configuration(argc > 1 ? argv[1] : "/etc/init.conf");

    struct service *console = find_console(1);
    for (int i = 0; i < count; i++)     // les autres d'abord
        if (&services[i] != console)
            start(&services[i]);
    start(console);

    while (console->state != STOPPED && console->state != FAILED) {
        while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
            on_exit(pid, status);
        for (int i = 0; i < count; i++)
            check(&services[i]);
        read_requests();
        if (changed)
            write_list();
        sleep_ms(STEP_MS);
        now++;
    }

    // Fin : deux secondes pour s'arrêter, puis SIGKILL
    show_console(1);                    // c'est là qu'on écrit
    printf("init: stopping the services\n");
    for (int i = 0; i < count; i++) {
        services[i].start_again = 0;
        stop(&services[i]);
    }
    for (int left = 1; left; now++) {
        left = 0;
        while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
            on_exit(pid, status);
        for (int i = 0; i < count; i++) {
            left += services[i].state == STOPPING;
            check(&services[i]);
        }
        if (left)
            sleep_ms(STEP_MS);
    }
    unlink("/run/services");
    sync();
    if (last_action) {                  // ne revient que si ce n'est pas possible
        power(last_action);
        complain("init", last_action == POWER_OFF ? "poweroff" : "reboot", errno);
        return 1;
    }
    return 0;
}
