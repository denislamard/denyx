// uname : le nom du système. -r : sa version, -m : le processeur, -a : tout
#include <stdio.h>
#include <unistd.h>
#include <denyx/version.h>

int main(int argc, char **argv)
{
    int option, system = argc < 2, release = 0, machine = 0;
    while ((option = getopt(argc, argv, "srma")) != -1) {
        if (option == '?') {
            fprintf(stderr, "usage: uname [-s] [-r] [-m] [-a]\n");
            return 2;
        }
        system |= option == 's' || option == 'a';
        release |= option == 'r' || option == 'a';
        machine |= option == 'm' || option == 'a';
    }
    const char *parts[] = { system ? "denyx" : 0, release ? DENYX_VERSION : 0,
                            machine ? "x86_64" : 0 };
    int first = 1;
    for (int i = 0; i < 3; i++)
        if (parts[i]) {
            printf("%s%s", first ? "" : " ", parts[i]);
            first = 0;
        }
    printf("\n");
    return 0;
}
