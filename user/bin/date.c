#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    char text[256];
    const char *format = "%a %d %b %Y %H:%M:%S %Z";
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-u") == 0)
            setenv("TZ", "UTC0", 1);
        else if (argv[i][0] == '+')
            format = argv[i] + 1;
        else {
            fprintf(stderr, "usage: date [-u] [+FORMAT]   (date +%%Y-%%m-%%d)\n");
            return 2;
        }
    time_t now = time(0);
    strftime(text, sizeof(text), format, localtime(&now));
    printf("%s\n", text);
    return 0;
}
