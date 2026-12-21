// ps : les processus. Tout vient d'un tableau écrit par le noyau, qui ne connaît que les
// numéros des utilisateurs : on les remplace par leurs noms.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <denyx/text.h>
#include <denyx/users.h>

#define USER_COLUMN 2

int main(void)
{
    char *line = 0;
    size_t room = 0;
    FILE *f = fopen("/proc/processes", "r");
    if (!f)
        return complain("ps", "/proc/processes", errno);
    while (getline(&line, &room, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        char *start = line, *end;
        for (int i = 0; ; i++, start = end) {   // une colonne : des espaces, puis un mot
            while (*start == ' ')
                start++;
            end = start;
            while (*end && *end != ' ')
                end++;
            if (i == USER_COLUMN || !*end)
                break;
        }
        char after = *end;
        long uid;
        *end = 0;
        const char *name = parse_number(start, &uid) ? user_name((uid_t)uid) : start;
        while (start > line && start[-1] == ' ')
            start--;
        *start = 0;
        printf("%s  %-8s", line, name);
        *end = after;
        printf("%s\n", end);
    }
    int error = ferror(f) ? errno : 0;
    free(line);
    fclose(f);
    return error ? complain("ps", "/proc/processes", error) : 0;
}
