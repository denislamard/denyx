// env : les variables transmises aux programmes. « env A=1 ls » lance ls avec A.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int i = 1;
    for (char *equal; i < argc && (equal = strchr(argv[i], '=')); i++) {
        *equal = 0;
        setenv(argv[i], equal + 1, 1);
    }
    if (i == argc) {
        for (char **e = environ; *e; e++)
            printf("%s\n", *e);
        return 0;
    }
    execvp(argv[i], argv + i);
    complain("env", argv[i], errno);
    return 127;
}
