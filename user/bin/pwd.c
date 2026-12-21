// pwd : affiche le dossier courant
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <unistd.h>
#include <denyx/text.h>

int main(void)
{
    char path[PATH_MAX];
    if (!getcwd(path, sizeof(path)))
        return complain("pwd", "current directory", errno);
    printf("%s\n", path);
    return 0;
}
