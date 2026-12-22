// user/bin/login/setup.c : le premier démarrage
//
// La clé ne contient aucun mot de passe : dans /etc/shadow, root a seulement « ! », qui
// ne convient à personne. C'est le signe que denyx démarre pour la première fois. On
// demande alors un nom et un mot de passe, qui sera aussi celui de root.
//
// L'écran : un cadre au milieu de la console, avec le nom de denyx en grandes lettres,
// puis les trois questions l'une sous l'autre. Il est entièrement redessiné après
// chaque réponse, avec des séquences ANSI (comme less ou top) :
//   ESC[2J      efface l'écran          ESC[ligne;colonneH   place le curseur
//   ESC[1m      gras                    ESC[31m...ESC[37m    une couleur, ESC[0m : normal
// Le clavier écrit ce qu'on tape là où est le curseur : on le pose donc au bout de la
// question avant de lire. Si la console est trop petite, ou si ce n'est pas une
// console, les questions sont posées ligne après ligne, sans cadre.
//
// Le mot de passe de root est écrit en dernier : si le courant est coupé avant, tout
// recommence au démarrage suivant.
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <denyx/version.h>
#include "login.h"

int is_first_start(void)
{
    char hash[PASSWORD_HASH_SIZE];
    return find_field("/etc/shadow", "root", 1, hash, sizeof(hash)) == 0 && strcmp(hash, "!") == 0;
}

// ── Ce qu'on affiche ──
#define WIDTH  66                       // le cadre, bords compris
#define HEIGHT 24

#define NORMAL "\033[0m"
#define BOLD   "\033[1m"
#define GRAY   "\033[90m"
#define RED    "\033[91m"
#define GREEN  "\033[92m"
#define CYAN   "\033[96m"
#define WHITE  "\033[97m"

// « denyx » en grandes lettres : 6 lignes, la dernière pour la queue du y
static const char *const logo[6] = {
    "    ██                                ",
    " █████   ████   █████   ██  ██  ██  ██",
    "██  ██  ██▄▄██  ██  ██  ██  ██   ████ ",
    "██  ██  ██▀▀▀▀  ██  ██   █████   ████ ",
    " █████   ████   ██  ██      ██  ██  ██",
    "                         ████         ",
};

enum { NAME, PASSWORD, AGAIN, DONE };   // la question en cours
enum { HINT, PROBLEM, GOOD };           // le genre de remarque

struct screen {
    int fancy;                          // 0 : ligne après ligne
    int top, left;                      // le coin du cadre, compté depuis 1
    int step;                           // NAME...DONE
    char name[USER_NAME_SIZE + 1];
    const char *message;                // sous les questions : une aide, ou ce qui ne va pas
    int kind;                           // HINT, PROBLEM ou GOOD
};

// Les lignes du cadre, comptées depuis son bord du haut
#define ROW_LOGO      2
#define ROW_VERSION   8
#define ROW_WELCOME   9
#define ROW_EXPLAIN   10
#define ROW_STEPS     12
#define ROW_LINE      13
#define ROW_NAME      15
#define ROW_PASSWORD  17
#define ROW_AGAIN     18
#define ROW_MESSAGE   20
#define ROW_FOOTER    22

static void go(const struct screen *s, int row, int column)
{
    printf("\033[%d;%dH", s->top + row, s->left + column);
}

// La largeur à l'écran : un caractère UTF-8 n'a qu'un octet qui ne soit pas 10xxxxxx
static int width_of(const char *text)
{
    int n = 0;
    for (; *text; text++)
        n += (*text & 0xC0) != 0x80;
    return n;
}

// Un texte centré dans le cadre
static void center(const struct screen *s, int row, const char *style, const char *text)
{
    go(s, row, (WIDTH - width_of(text)) / 2);
    printf("%s%s" NORMAL, style, text);
}

static void frame(const struct screen *s)
{
    char line[WIDTH * 3 + 1];           // ─ prend 3 octets en UTF-8
    size_t n = 0;
    for (int i = 0; i < WIDTH - 2; i++)
        n += (size_t)snprintf(line + n, sizeof(line) - n, "─");
    go(s, 0, 0);
    printf(CYAN "╭%s╮", line);
    for (int row = 1; row < HEIGHT - 1; row++) {
        go(s, row, 0);
        printf("│%*s│", WIDTH - 2, "");
    }
    go(s, HEIGHT - 1, 0);
    printf("╰%s╯" NORMAL, line);
}

// « ● Name » : la marque dit si la question est faite, en cours ou à venir
static void step_mark(const struct screen *s, int column, int step, const char *title)
{
    int at = s->step == AGAIN ? PASSWORD : s->step;    // deux questions, une étape
    go(s, ROW_STEPS, column);
    if (at > step || at == DONE)
        printf(GREEN "● " GRAY "%s" NORMAL, title);
    else if (at == step)
        printf(CYAN "● " BOLD WHITE "%s" NORMAL, title);
    else
        printf(GRAY "○ %s" NORMAL, title);
}

static void field(const struct screen *s, int row, int step, const char *label, const char *value)
{
    go(s, row, 6);
    printf("%s%-10s" NORMAL, s->step == step ? BOLD WHITE : GRAY, label);
    printf("%s▸ " NORMAL, s->step == step ? CYAN : GRAY);
    if (s->step > step)
        printf(WHITE "%s" NORMAL, value);
}

static void draw(const struct screen *s)
{
    printf("\033[2J");
    frame(s);
    for (int i = 0; i < 6; i++)
        center(s, ROW_LOGO + i, BOLD CYAN, logo[i]);
    center(s, ROW_VERSION, GRAY, "version " DENYX_VERSION);
    center(s, ROW_WELCOME, BOLD WHITE, "Welcome! This is the first start of denyx.");
    center(s, ROW_EXPLAIN, GRAY, "Create your account. Its password will also be root's.");
    step_mark(s, 6, NAME, "Your name");
    step_mark(s, 24, PASSWORD, "Your password");
    step_mark(s, 46, DONE, "Ready");
    go(s, ROW_LINE, 4);
    printf(GRAY);
    for (int i = 0; i < WIDTH - 8; i++)
        printf("─");
    printf(NORMAL);
    field(s, ROW_NAME, NAME, "Name", s->name);
    field(s, ROW_PASSWORD, PASSWORD, "Password", "••••••••");   // toujours 8 : rien n'est dit
    field(s, ROW_AGAIN, AGAIN, "Again", "••••••••");
    if (s->message) {
        go(s, ROW_MESSAGE, 6);
        static const char *const looks[] = { [HINT] = GRAY, [PROBLEM] = RED "× ",
                                             [GOOD] = GREEN "● " };
        printf("%s%s" NORMAL, looks[s->kind], s->message);
    }
    center(s, ROW_FOOTER, GRAY, s->step == DONE ? "Starting your session..."
                                                : "Press Enter after each answer");
    // Le curseur, là où la réponse va s'écrire
    if (s->step == NAME)
        go(s, ROW_NAME, 18);
    else if (s->step == PASSWORD)
        go(s, ROW_PASSWORD, 18);
    else if (s->step == AGAIN)
        go(s, ROW_AGAIN, 18);
    fflush(stdout);
}

// Une remarque : dans le cadre, ou sur sa ligne
static void say(struct screen *s, int kind, const char *text)
{
    s->message = text;
    s->kind = kind;
    if (!s->fancy)
        printf("%s\n", text);
}

// ── Les questions ──
static void ask_name(struct screen *s)
{
    say(s, HINT, "Letters a-z, then also digits, - and _. For example: anne");
    for (;;) {
        gid_t gid;
        struct user u;
        if (s->fancy)
            draw(s);
        if (!read_answer(s->fancy ? "" : "your name: ", s->name, sizeof(s->name)))
            continue;
        if (!is_user_name(s->name))
            say(s, PROBLEM, "Only the letters a-z, then also 0-9, - and _");
        else if ((find_user(s->name, &u) == 0 && u.uid < FIRST_USER)
                 || (find_group(s->name, &gid) == 0 && gid < FIRST_USER))
            say(s, PROBLEM, "The system already uses this name.");
        else
            return;
    }
}

static void ask_password(struct screen *s, char *password, size_t size)
{
    char again[128];
    static char rule[64];
    snprintf(rule, sizeof(rule), "At least %d characters. Nothing shows while you type.",
             SHORTEST_PASSWORD);
    s->step = PASSWORD;
    say(s, HINT, rule);
    for (;;) {
        s->step = PASSWORD;
        if (s->fancy)
            draw(s);
        if (read_secret(s->fancy ? "" : "password: ", password, size) < 0)
            continue;
        if (strlen(password) < SHORTEST_PASSWORD) {
            say(s, PROBLEM, rule);
            continue;
        }
        s->step = AGAIN;
        if (s->fancy) {
            say(s, HINT, "The same password again, to be sure of it.");
            draw(s);
        }
        if (read_secret(s->fancy ? "" : "again: ", again, sizeof(again)) < 0)
            continue;
        int same = strcmp(password, again) == 0;
        memset(again, 0, sizeof(again));
        if (same)
            return;
        say(s, PROBLEM, "They are not the same. Choose the password again.");
    }
}

// ── Les fichiers de départ ──
// Ce que le projet pose dans rootfs/home arrive dans /home, et appartient à root. Le
// compte du premier démarrage le reçoit : tout ce qui, dans /home, est encore à root
// est déplacé dans son dossier, puis lui est donné. rename ne recopie rien : il change
// seulement le dossier où le fichier est inscrit. Les comptes créés plus tard avec
// adduser n'ont que les fichiers de /etc/skel.
// Ces fonctions renvoient 0, ou -1 avec la raison dans errno.

// Donne ce fichier, ou ce dossier et tout ce qu'il contient
static int give(const char *path, const struct user *u)
{
    struct stat info;
    if (chown(path, u->uid, u->gid) < 0 || stat(path, &info) < 0)
        return -1;
    if (!S_ISDIR(info.st_mode))
        return 0;
    DIR *d = opendir(path);
    if (!d)
        return -1;
    struct dirent *e;
    int error = 0;
    while (!error && (e = readdir(d))) {
        char inside[PATH_MAX];
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (snprintf(inside, sizeof(inside), "%s/%s", path, e->d_name) >= (int)sizeof(inside))
            error = ENAMETOOLONG;
        else if (give(inside, u) < 0)
            error = errno;
    }
    closedir(d);
    errno = error;
    return error ? -1 : 0;
}

// Le nom d'une chose de /home qui est encore à root. Renvoie 0 s'il n'y en a plus.
static int next_to_give(char name[NAME_MAX + 1])
{
    struct stat info;
    char path[PATH_MAX];
    DIR *d = opendir("/home");
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        snprintf(path, sizeof(path), "/home/%s", e->d_name);
        if (stat(path, &info) == 0 && info.st_uid == 0) {
            snprintf(name, NAME_MAX + 1, "%s", e->d_name);
            found = 1;
        }
    }
    if (d)
        closedir(d);
    return found;
}

// Un à la fois : on ne déplace pas ce que contient un dossier pendant qu'on le lit
static int give_home_files(const struct user *u)
{
    char name[NAME_MAX + 1], from[PATH_MAX], to[PATH_MAX];
    while (next_to_give(name)) {
        snprintf(from, sizeof(from), "/home/%s", name);
        snprintf(to, sizeof(to), "%s/%s", u->home, name);
        if (rename(from, to) < 0 || give(to, u) < 0)
            return -1;
    }
    return 0;
}

// Renvoie 0, ou la raison (un numéro d'errno)
static int create(const char *name, const char *password, struct user *u)
{
    // Un essai interrompu a pu laisser une partie du compte
    const char *const files[] = { "/etc/passwd", "/etc/shadow", "/etc/group" };
    if (lock_users() < 0)
        return errno;
    int failed = 0;
    for (int i = 0; i < 3 && !failed; i++)
        failed = change_user_line(files[i], name, 0) < 0;
    if (!failed && add_user(name, "") < 0 && errno != EEXIST)   // EEXIST : son dossier
        failed = 1;
    if (!failed)
        failed = join_group("admin", name) < 0;
    int error = failed ? errno : 0;
    unlock_users();
    if (!error && (find_user(name, u) < 0 || chown(u->home, u->uid, u->gid) < 0
                   || give_home_files(u) < 0 || set_password(name, password) < 0))
        error = errno;
    if (error)
        return error;
    sync();
    error = set_password("root", password) < 0 ? errno : 0;
    sync();
    return error;
}

int set_up(struct user *u)
{
    struct screen s = { 0 };
    char password[128];
    int columns, rows;
    if (console_size(1, &columns, &rows) == 0 && columns >= WIDTH && rows >= HEIGHT) {
        s.fancy = 1;
        s.left = (columns - WIDTH) / 2 + 1;
        s.top = (rows - HEIGHT) / 2 + 1;
    } else
        printf("\nWelcome to denyx! This is its first start.\n"
               "Choose your name and a password. The same password will be the one of root.\n\n");
    ask_name(&s);
    ask_password(&s, password, sizeof(password));
    int error = create(s.name, password, u);
    memset(password, 0, sizeof(password));

    static char done[64];
    if (!error)
        snprintf(done, sizeof(done), "The account %s is ready.", s.name);
    else
        snprintf(done, sizeof(done), "The account is not ready: %s.", strerror(error));
    s.step = error ? AGAIN : DONE;
    say(&s, error ? PROBLEM : GOOD, done);
    if (s.fancy) {
        draw(&s);
        printf("\033[?25l");            // sans curseur pendant l'attente
        fflush(stdout);
        sleep_ms(error ? 4000 : 1500);  // le temps de lire
        printf("\033[?25h" NORMAL "\033[2J\033[H");
    }
    if (!error)
        return 0;
    // Sans cela, personne ne pourrait entrer pour voir ce qui ne va pas
    complain("login", s.name, error);
    printf("The account is not ready. You are root, and this will be asked again at the next start.\n\n");
    return find_user("root", u);
}
