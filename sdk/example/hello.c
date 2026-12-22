// hello.c : un programme pour denyx, compilé sur le PC avec denyx-cc
//
//   make               fabrique « hello » (voir le makefile)
//   ./hello one two    à lancer dans denyx
#include "greet.h"
#include <stdio.h>
#include <denyx/version.h>

int main(int argc, char **argv)
{
    printf("A program compiled on Linux by clang, running on denyx %s\n", DENYX_VERSION);
    if (argc < 2)
        greet("world");
    for (int i = 1; i < argc; i++)
        greet(argv[i]);
    return 0;
}
