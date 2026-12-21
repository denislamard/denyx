// rmdir : efface des dossiers vides
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int result = 0;
    if (argc < 2) {
        fprintf(stderr, "usage: rmdir DIRECTORY...\n");
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        if (rmdir(argv[i]) < 0)
            result = complain("rmdir", argv[i], errno);
    }
    return result;
}
