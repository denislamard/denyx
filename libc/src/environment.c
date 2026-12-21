// libc/src/environment.c : les variables d'environnement, et lancer un programme
#include "libc.h"

char **environ;                 // rempli par crt0 avec ce que le noyau a posé

static int owned;               // le tableau vient de malloc, on peut le remplacer

static size_t length_of_name(const char *text)
{
    size_t n = 0;
    while (text[n] && text[n] != '=')
        n++;
    return n;
}

char *getenv(const char *name)
{
    size_t n = strlen(name);
    for (char **e = environ; *e; e++)
        if (length_of_name(*e) == n && strncmp(*e, name, n) == 0)
            return (*e)[n] ? *e + n + 1 : "";
    return 0;
}

// Refait le tableau à chaque fois : il est petit, et change rarement. value 0 : l'enlève.
static int change(const char *name, const char *value)
{
    size_t n = strlen(name), count = 0, kept = 0;
    if (!n || strchr(name, '='))
        return (int)libc_fail(EINVAL);
    while (environ[count])
        count++;
    char **list = malloc((count + 2) * sizeof(*list));
    char *text = value ? malloc(n + strlen(value) + 2) : 0;
    if (!list || (value && !text)) {
        free(list);
        free(text);
        return (int)libc_fail(ENOMEM);
    }
    for (size_t i = 0; i < count; i++)
        if (length_of_name(environ[i]) != n || strncmp(environ[i], name, n))
            list[kept++] = environ[i];
    if (value) {
        snprintf(text, n + strlen(value) + 2, "%s=%s", name, value);
        list[kept++] = text;
    }
    list[kept] = 0;
    if (owned)
        free(environ);
    environ = list;
    owned = 1;
    return 0;
}

int setenv(const char *name, const char *value, int replace)
{
    return !replace && getenv(name) ? 0 : change(name, value);
}

int unsetenv(const char *name) { return change(name, 0); }

// Essaie chaque dossier de $PATH, jusqu'à en trouver un où le programme existe
int execvp(const char *name, char *const argv[])
{
    char path[PATH_SIZE];
    const char *folder = getenv("PATH");
    if (strchr(name, '/') || !folder)
        return execv(name, argv);
    errno = ENOENT;
    while (*name && folder && *folder) {
        const char *end = strchr(folder, ':');
        size_t length = end ? (size_t)(end - folder) : strlen(folder);
        if (length + strlen(name) + 2 <= sizeof(path)) {
            memcpy(path, folder, length);
            snprintf(path + length, sizeof(path) - length, "/%s", name);
            if (execv(path, argv) < 0 && errno != ENOENT)
                return -1;              // il existe, mais ne démarre pas
        }
        folder = end ? end + 1 : 0;
    }
    return -1;
}

// Les arguments un par un : on en fait un tableau
#define MAX_ARGUMENTS 64

static int collect(const char *first, va_list args, char *list[MAX_ARGUMENTS + 1])
{
    int count = 0;
    for (const char *a = first; a; a = va_arg(args, const char *)) {
        if (count == MAX_ARGUMENTS)
            return (int)libc_fail(E2BIG);
        list[count++] = (char *)a;
    }
    list[count] = 0;
    return 0;
}

int execl(const char *path, const char *arg, ...)
{
    char *list[MAX_ARGUMENTS + 1];
    va_list args;
    va_start(args, arg);
    int error = collect(arg, args, list);
    va_end(args);
    return error ? error : execv(path, list);
}

int execlp(const char *name, const char *arg, ...)
{
    char *list[MAX_ARGUMENTS + 1];
    va_list args;
    va_start(args, arg);
    int error = collect(arg, args, list);
    va_end(args);
    return error ? error : execvp(name, list);
}
