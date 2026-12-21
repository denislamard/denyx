// libc/src/condition.c : ce que veulent dire « test » et « [ ] »
//
// Le shell et /bin/test s'en servent tous les deux.
#include "libc.h"
#include <sys/stat.h>

// Renvoient 1 si c'est vrai, 0 si c'est faux, -1 si l'on ne comprend pas
static int compare(const char *a, const char *how, const char *b)
{
    static const char *const names[] = { "-eq", "-ne", "-lt", "-le", "-gt", "-ge" };
    long x, y;
    if (strcmp(how, "=") == 0 || strcmp(how, "==") == 0)
        return strcmp(a, b) == 0;
    if (strcmp(how, "!=") == 0)
        return strcmp(a, b) != 0;
    if (!parse_number(a, &x) || !parse_number(b, &y))
        return -1;
    int answers[] = { x == y, x != y, x < y, x <= y, x > y, x >= y };
    for (int i = 0; i < 6; i++)
        if (strcmp(how, names[i]) == 0)
            return answers[i];
    return -1;
}

static int check(const char *what, const char *value)
{
    struct stat info;
    if (strcmp(what, "-z") == 0)
        return !*value;
    if (strcmp(what, "-n") == 0)
        return *value != 0;
    if (strcmp(what, "-r") == 0)
        return access(value, R_OK) == 0;
    if (strcmp(what, "-w") == 0)
        return access(value, W_OK) == 0;
    if (strcmp(what, "-x") == 0)
        return access(value, X_OK) == 0;
    int exists = stat(value, &info) == 0;
    if (strcmp(what, "-e") == 0)
        return exists;
    if (strcmp(what, "-f") == 0)
        return exists && S_ISREG(info.st_mode);
    if (strcmp(what, "-d") == 0)
        return exists && S_ISDIR(info.st_mode);
    if (strcmp(what, "-s") == 0)
        return exists && info.st_size > 0;
    return -1;
}

int condition(int count, char **w)
{
    int no = 0, answer = -1;
    // Avec trois mots, celui du milieu dit quoi faire : [ ! = x ] compare « ! »
    while (count > 1 && strcmp(*w, "!") == 0
           && !(count == 3 && compare(w[0], w[1], w[2]) >= 0))
        no = !no, w++, count--;
    if (count == 0)
        answer = 0;
    else if (count == 1)
        answer = w[0][0] != 0;
    else if (count == 2)
        answer = check(w[0], w[1]);
    else if (count == 3)
        answer = compare(w[0], w[1], w[2]);
    return answer < 0 ? -1 : answer != no;
}
