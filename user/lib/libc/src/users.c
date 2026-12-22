// libc/src/users.c : les noms des utilisateurs et des groupes
//
//   /etc/passwd   nom:x:numéro:groupe:nom complet:dossier:shell
//   /etc/group    nom:x:numéro:membre,membre
//   /etc/shadow   nom:empreinte du mot de passe        (lisible par root seulement)
// Le « x » est un souvenir des premiers Unix, où l'empreinte était là, visible de tous.
//
// Toutes ces fonctions renvoient 0, ou -1 avec la raison dans errno.
#include "libc.h"
#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <denyx/users.h>

#define LOCK      "/run/users.lock"
#define LINE_SIZE 512

// Copie le champ n° `index` (à partir de 0) d'une ligne « a:b:c »
int libc_copy_field(const char *line, int index, char *to, size_t size)
{
    while (index--) {
        line = strchr(line, ':');
        if (!line++)
            return (int)libc_fail(ENOENT);
    }
    size_t n = strcspn(line, ":\n");
    if (n >= size)
        return (int)libc_fail(ENAMETOOLONG);
    memcpy(to, line, n);
    to[n] = 0;
    return 0;
}
#define copy_field libc_copy_field

// La première ligne où ce champ vaut `value`, sans son \n
static int find_line(const char *path, int index, const char *value, char *line, size_t size)
{
    char field[128], *text = 0;
    size_t room = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    int found = 0;
    while (!found && getline(&text, &room, f) > 0) {
        text[strcspn(text, "\n")] = 0;
        if (copy_field(text, index, field, sizeof(field)) == 0 && strcmp(field, value) == 0)
            found = 1;
    }
    int error = ferror(f) ? errno : 0;
    fclose(f);
    if (found && snprintf(line, size, "%s", text) >= (int)size)
        error = ENAMETOOLONG;
    free(text);
    return error ? (int)libc_fail(error) : found ? 0 : (int)libc_fail(ENOENT);
}

int find_field(const char *path, const char *name, int index, char *to, size_t size)
{
    char line[LINE_SIZE];
    return find_line(path, 0, name, line, sizeof(line)) < 0 ? -1 : copy_field(line, index, to, size);
}

static int number_field(const char *line, int index, unsigned *value)
{
    char field[16];
    long n;
    if (copy_field(line, index, field, sizeof(field)) || !parse_number(field, &n)
        || n < 0 || n > 0x7FFFFFFF)
        return 0;
    *value = (unsigned)n;
    return 1;
}

static int find_by(int index, const char *value, struct user *u)
{
    char line[LINE_SIZE];
    if (find_line("/etc/passwd", index, value, line, sizeof(line)) < 0)
        return -1;
    // Une ligne abîmée ne doit surtout pas donner l'utilisateur 0
    if (copy_field(line, 0, u->name, sizeof(u->name)) || !number_field(line, 2, &u->uid)
        || !number_field(line, 3, &u->gid) || copy_field(line, 4, u->full_name, sizeof(u->full_name))
        || copy_field(line, 5, u->home, sizeof(u->home))
        || copy_field(line, 6, u->shell, sizeof(u->shell)))
        return (int)libc_fail(EINVAL);
    return 0;
}

int find_user(const char *name, struct user *u)
{
    return find_by(0, name, u);
}

int find_user_number(uid_t uid, struct user *u)
{
    char text[16];
    snprintf(text, sizeof(text), "%u", uid);
    return find_by(2, text, u);
}

int find_group(const char *name, gid_t *gid)
{
    char line[LINE_SIZE];
    if (find_line("/etc/group", 0, name, line, sizeof(line)) < 0)
        return -1;
    return number_field(line, 2, gid) ? 0 : (int)libc_fail(EINVAL);
}

// ls demande souvent le même : on garde le dernier
const char *user_name(uid_t uid)
{
    static char name[USER_NAME_SIZE];
    static uid_t last = (uid_t)-1;
    struct user u;
    if (uid != last) {
        if (find_user_number(uid, &u))
            snprintf(u.name, sizeof(u.name), "%u", uid);
        memcpy(name, u.name, sizeof(name));
        last = uid;
    }
    return name;
}

const char *group_name(gid_t gid)
{
    static char name[USER_NAME_SIZE];
    static gid_t last = (gid_t)-1;
    char line[LINE_SIZE], text[16];
    if (gid != last) {
        snprintf(text, sizeof(text), "%u", gid);
        if (find_line("/etc/group", 2, text, line, sizeof(line))
            || copy_field(line, 0, name, sizeof(name)))
            snprintf(name, sizeof(name), "%u", gid);
        last = gid;
    }
    return name;
}

static int is_member(const char *members, const char *name)     // « anne,denis »
{
    size_t n = strlen(name);
    for (const char *m = members; m; m = strchr(m, ',')) {
        m += *m == ',';
        if (strncmp(m, name, n) == 0 && (!m[n] || m[n] == ','))
            return 1;
    }
    return 0;
}

int groups_of(const struct user *u, gid_t groups[MAX_GROUPS])
{
    char members[LINE_SIZE], *line = 0;
    size_t room = 0;
    int count = 0;
    FILE *f = fopen("/etc/group", "r");
    if (!f)
        return 0;
    while (count < MAX_GROUPS && getline(&line, &room, f) > 0) {
        gid_t gid;
        if (copy_field(line, 3, members, sizeof(members)) == 0 && is_member(members, u->name)
            && number_field(line, 2, &gid) && gid != u->gid)
            groups[count++] = gid;
    }
    free(line);
    fclose(f);
    return count;
}

int user_in_group(uid_t uid, const char *group)
{
    gid_t groups[MAX_GROUPS], gid;
    struct user u;
    if (find_user_number(uid, &u) || find_group(group, &gid))
        return 0;
    int count = groups_of(&u, groups), found = u.gid == gid;
    while (count--)
        found |= groups[count] == gid;
    return found;
}

// Les groupes d'abord : ensuite, on n'en a plus le droit
int become_user(const struct user *u)
{
    gid_t groups[MAX_GROUPS];
    int count = groups_of(u, groups);
    if (setgroups((size_t)count, groups) < 0 || setgid(u->gid) < 0 || setuid(u->uid) < 0)
        return -1;
    setenv("HOME", u->home, 1);
    setenv("USER", u->name, 1);
    setenv("SHELL", u->shell, 1);
    setenv("PATH", "/bin", 1);
    umask(022);
    return 0;
}

// ── À la manière standard : pwd.h et grp.h ──
static struct passwd *passwd_from(const struct user *found)
{
    static struct user u;
    static struct passwd p;
    u = *found;
    p = (struct passwd){ u.name, "x", u.uid, u.gid, u.full_name, u.home, u.shell };
    return &p;
}

struct passwd *getpwnam(const char *name)
{
    struct user u;
    return find_user(name, &u) < 0 ? 0 : passwd_from(&u);
}

struct passwd *getpwuid(uid_t uid)
{
    struct user u;
    return find_user_number(uid, &u) < 0 ? 0 : passwd_from(&u);
}

#define MAX_MEMBERS 64
static struct group *group_from_line(const char *line)
{
    static char name[USER_NAME_SIZE], members[LINE_SIZE];
    static char *list[MAX_MEMBERS + 1];
    static struct group g;
    gid_t gid;
    if (copy_field(line, 0, name, sizeof(name)) || !number_field(line, 2, &gid)
        || copy_field(line, 3, members, sizeof(members)))
        return 0;
    int count = 0;
    for (char *m = members, *rest; count < MAX_MEMBERS && (m = strtok_r(m, ",", &rest)); m = 0)
        list[count++] = m;
    list[count] = 0;
    g = (struct group){ name, "x", gid, list };
    return &g;
}

struct group *getgrnam(const char *name)
{
    char line[LINE_SIZE];
    return find_line("/etc/group", 0, name, line, sizeof(line)) < 0 ? 0 : group_from_line(line);
}

struct group *getgrgid(gid_t gid)
{
    char line[LINE_SIZE], text[16];
    snprintf(text, sizeof(text), "%u", gid);
    return find_line("/etc/group", 2, text, line, sizeof(line)) < 0 ? 0 : group_from_line(line);
}

// ── Modifier ces fichiers ──
// Un programme setuid est lancé par n'importe qui, qui a pu fermer les fichiers 0, 1 et 2.
// Le prochain ouvert prendrait leur numéro, et un simple printf écrirait dedans.
void protect_files(void)
{
    int fd;
    do
        fd = open("/dev/null", O_RDWR);
    while (fd >= 0 && fd < 3);
    if (fd >= 0)
        close(fd);
}

// Un seul à la fois. Le verrou d'un programme tué reste : au bout de 5 s, on passe outre.
int lock_users(void)
{
    int fd = -1;
    errno = EEXIST;
    for (int i = 0; i < 50 && fd < 0 && errno == EEXIST; i++) {
        if (i)
            sleep_ms(100);
        fd = open(LOCK, O_WRONLY | O_CREAT | O_EXCL, 0600);
    }
    if (fd < 0)
        return errno == EEXIST ? 0 : -1;
    return close(fd);
}

void unlock_users(void)
{
    unlink(LOCK);
}

// On écrit un nouveau fichier à côté, puis il prend la place de l'ancien : à tout
// moment, il y en a un complet, même si le courant est coupé
int change_user_line(const char *path, const char *name, const char *line)
{
    char new_path[PATH_SIZE], field[128], *text = 0;
    size_t room = 0;
    struct stat info;
    snprintf(new_path, sizeof(new_path), "%s.new", path);
    if (stat(path, &info) < 0)
        return -1;
    FILE *in = fopen(path, "r");
    if (!in)
        return -1;
    unlink(new_path);
    mode_t old_umask = umask(077);
    FILE *out = fopen(new_path, "wx");
    umask(old_umask);
    int done = 0, error = out ? 0 : errno;
    while (!error && getline(&text, &room, in) > 0) {
        text[strcspn(text, "\n")] = 0;
        const char *kept = text;
        if (copy_field(text, 0, field, sizeof(field)) == 0 && strcmp(field, name) == 0) {
            kept = done ? 0 : line;
            done = 1;
        }
        if (kept)
            fprintf(out, "%s\n", kept);
    }
    if (!error && !done && line)
        fprintf(out, "%s\n", line);
    if (!error && ferror(in))
        error = errno ? errno : EIO;
    free(text);
    fclose(in);
    if (out && fclose(out) < 0 && !error)
        error = errno;
    if (!error && (chown(new_path, info.st_uid, info.st_gid) < 0
                   || chmod(new_path, info.st_mode & 07777) < 0 || rename(new_path, path) < 0))
        error = errno;
    if (error) {
        unlink(new_path);
        return (int)libc_fail(error);
    }
    return 0;
}

int set_password(const char *name, const char *password)
{
    char hash[PASSWORD_HASH_SIZE], line[PASSWORD_HASH_SIZE + USER_NAME_SIZE + 2];
    if (hash_password(password, hash) < 0 || lock_users() < 0)
        return -1;
    snprintf(line, sizeof(line), "%s:%s", name, hash);
    int result = change_user_line("/etc/shadow", name, line), error = errno;
    unlock_users();
    errno = error;
    return result;
}

// ── Créer un utilisateur ──
// Des lettres et des chiffres : les fichiers de /etc se servent de « : » et « , »
int is_user_name(const char *s)
{
    size_t n = 0;
    for (; s[n]; n++)
        if (!((s[n] >= 'a' && s[n] <= 'z') || (n && s[n] >= '0' && s[n] <= '9')
              || (n && (s[n] == '-' || s[n] == '_'))))
            return 0;
    return n > 0 && n < USER_NAME_SIZE;
}

// Un numéro qui n'a jamais servi : sinon, il hériterait des fichiers de l'ancien
static unsigned new_number(void)
{
    struct stat info;
    char path[PATH_SIZE], *line = 0;
    size_t room = 0;
    unsigned number = FIRST_USER;
    DIR *d = opendir("/home");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        snprintf(path, sizeof(path), "/home/%s", e->d_name);
        if (stat(path, &info) == 0 && info.st_uid >= number)
            number = info.st_uid + 1;
    }
    if (d)
        closedir(d);
    const char *const files[] = { "/etc/passwd", "/etc/group" };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(files[i], "r");
        while (f && getline(&line, &room, f) > 0) {     // nom:x:numéro:...
            unsigned n;
            if (number_field(line, 2, &n) && n >= number && n < 1u << 30)
                number = n + 1;
        }
        if (f)
            fclose(f);
    }
    free(line);
    return number;
}

// ── Le dossier d'un nouveau compte ──
// /etc/skel (« skeleton », le squelette) en est le modèle, comme sous Linux : chaque
// fichier qui s'y trouve est copié dans le dossier du nouvel utilisateur, et lui est
// donné. C'est ainsi qu'il reçoit son .shrc, que le shell lit en démarrant. Les
// sous-dossiers de /etc/skel ne sont pas copiés.
#define SKELETON "/etc/skel"

static int copy_file(const char *from, const char *to, mode_t mode, uid_t uid, gid_t gid)
{
    char buffer[512];
    ssize_t got = 0;
    int in = open(from, O_RDONLY);
    if (in < 0)
        return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, mode);
    int failed = out < 0;
    while (!failed && (got = read(in, buffer, sizeof(buffer))) > 0)
        failed = write(out, buffer, (size_t)got) != got;
    // chmod : open a retiré les droits que umask interdit
    failed = failed || got < 0 || chmod(to, mode) < 0 || chown(to, uid, gid) < 0;
    int error = errno;                  // close ne doit pas faire oublier la raison
    close(in);
    if (out >= 0)
        close(out);
    return failed ? (int)libc_fail(error) : 0;
}

// Sans /etc/skel, le dossier reste vide : ce n'est pas une erreur
static int copy_skeleton(const char *home, uid_t uid, gid_t gid)
{
    struct stat info;
    char from[PATH_SIZE], to[PATH_SIZE];
    DIR *d = opendir(SKELETON);
    struct dirent *e;
    int failed = 0, error = 0;
    while (d && !failed && (e = readdir(d))) {
        snprintf(from, sizeof(from), SKELETON "/%s", e->d_name);
        snprintf(to, sizeof(to), "%s/%s", home, e->d_name);
        if (stat(from, &info) == 0 && S_ISREG(info.st_mode)
            && copy_file(from, to, info.st_mode & 0777, uid, gid) < 0) {
            failed = 1;
            error = errno;
        }
    }
    if (d)
        closedir(d);
    return failed ? (int)libc_fail(error) : 0;
}

int add_user(const char *name, const char *full_name)
{
    struct user u;
    char line[512];
    unsigned number = new_number();
    gid_t gid;
    if (find_user(name, &u) == 0 || find_group(name, &gid) == 0)
        return (int)libc_fail(EEXIST);
    snprintf(line, sizeof(line), "%s:x:%u:", name, number);
    if (change_user_line("/etc/group", name, line) < 0)
        return -1;
    snprintf(line, sizeof(line), "%s:!", name);         // aucun mot de passe ne convient
    if (change_user_line("/etc/shadow", name, line) < 0)
        return -1;
    snprintf(line, sizeof(line), "%s:x:%u:%u:%s:/home/%s:/bin/sh", name, number, number,
             full_name, name);
    if (change_user_line("/etc/passwd", name, line) < 0)
        return -1;
    char home[PATH_SIZE];
    snprintf(home, sizeof(home), "/home/%s", name);
    // EEXIST : le compte est fait, sans le dossier
    if (mkdir(home, 0700) < 0 || chmod(home, 0700) < 0)
        return -1;
    // Les fichiers d'abord, tant que le dossier est encore à root : personne d'autre
    // ne peut y glisser les siens
    if (copy_skeleton(home, number, number) < 0)
        return -1;
    return chown(home, number, number);
}

// Ajoute ce nom à « admin:x:10:anne,denis »
int join_group(const char *group, const char *name)
{
    char line[LINE_SIZE], members[LINE_SIZE];
    if (find_line("/etc/group", 0, group, line, sizeof(line)) < 0
        || copy_field(line, 3, members, sizeof(members)) < 0)
        return -1;
    if (is_member(members, name))
        return 0;
    size_t n = strlen(line);
    if (n + strlen(name) + 2 > sizeof(line))
        return (int)libc_fail(ENAMETOOLONG);
    snprintf(line + n, sizeof(line) - n, "%s%s", members[0] ? "," : "", name);
    return change_user_line("/etc/group", group, line);
}
