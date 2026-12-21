// test : vérifie une condition. Le shell a la même, ce programme sert aux autres.
#include <stdio.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int answer = condition(argc - 1, argv + 1);
    if (answer < 0) {
        fprintf(stderr, "usage: %s\n", CONDITION_HELP);
        return 2;
    }
    return !answer;
}
