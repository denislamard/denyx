// mkdir : crée des dossiers
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int result = 0;
    if (argc < 2) {
        fprintf(stderr, "usage: mkdir DIRECTORY...\n");
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i], 0777) < 0)
            result = complain("mkdir", argv[i], errno);
    }
    return result;
}
