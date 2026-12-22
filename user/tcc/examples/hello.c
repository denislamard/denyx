// hello.c : un premier programme à compiler dans denyx
//
//   tcc hello.c -o hello       le compiler
//   ./hello one two            le lancer
#include <stdio.h>

int main(int argc, char **argv)
{
    printf("Hello from a program compiled in denyx!\n");
    for (int i = 1; i < argc; i++)
        printf("  argument %d: %s\n", i, argv[i]);
    return 0;
}
