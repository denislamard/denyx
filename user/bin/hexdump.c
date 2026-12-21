// hexdump : les octets, en hexadécimal et en texte
//   -s N   commence à l'octet N     -n N   n'en montre que N
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <denyx/text.h>

static long start, wanted = -1;

static void show(long at, const uint8_t *bytes, long n)
{
    char line[100];
    int length = snprintf(line, sizeof(line), "%08lx ", (unsigned long)at);
    for (long i = 0; i < 16; i++)
        length += snprintf(line + length, sizeof(line) - (size_t)length,
                           i == 8 ? (i < n ? "  %02x" : "    ") : i < n ? " %02x" : "   ",
                           i < n ? bytes[i] : 0);
    length += snprintf(line + length, sizeof(line) - (size_t)length, "  ");
    for (long i = 0; i < n; i++)
        line[length++] = bytes[i] >= ' ' && bytes[i] < 127 ? (char)bytes[i] : '.';
    line[length] = 0;
    printf("%s\n", line);
}

static int dump(int fd, const char *path)
{
    uint8_t bytes[16];
    long at = 0, skip = start, n = 1;
    if (skip && lseek(fd, skip, SEEK_SET) >= 0) {
        at = skip;
        skip = 0;
    }
    while (n > 0 && wanted != 0) {
        long length = 0, most = wanted >= 0 && wanted < 16 && !skip ? wanted : 16;
        if (skip && skip < most)
            most = skip;
        while (length < most && (n = read(fd, bytes + length, (size_t)(most - length))) > 0)
            length += n;
        if (skip)                       // un tube : lire sans montrer
            skip -= length;
        else if (length) {
            show(at, bytes, length);
            wanted -= wanted > 0 ? length : 0;
        }
        at += length;
    }
    return n < 0 ? complain("hexdump", path, errno) : 0;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "s:n:")) != -1) {
        long value = -1;
        if (option == '?' || !parse_number(optarg, &value) || value < 0) {
            fprintf(stderr, "usage: hexdump [-s START] [-n COUNT] [FILE]\n");
            return 2;
        }
        *(option == 's' ? &start : &wanted) = value;
    }
    if (optind == argc)
        return dump(0, "input");
    int fd = open(argv[optind], O_RDONLY);
    return fd < 0 ? complain("hexdump", argv[optind], errno) : dump(fd, argv[optind]);
}
