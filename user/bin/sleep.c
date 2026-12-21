// sleep : attend un nombre de secondes
#include <stdio.h>
#include <denyx/system.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    long seconds;
    if (argc != 2 || !parse_number(argv[1], &seconds) || seconds < 0 || seconds > 1000000) {
        fprintf(stderr, "usage: sleep SECONDS\n");
        return 2;
    }
    return sleep_ms(seconds * 1000) < 0;
}
