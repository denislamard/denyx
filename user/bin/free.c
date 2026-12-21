// free : la mémoire
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <denyx/text.h>

int main(void)
{
    uint64_t left = 0, total = 0;
    char texts[3][24], line[128], name[32];
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return complain("free", "/proc/meminfo", errno);
    while (fgets(line, sizeof(line), f)) {      // MemFree:    251592 kB
        unsigned long value;
        if (sscanf(line, "%31s %lu", name, &value) != 2)
            continue;
        if (strcmp(name, "MemFree:") == 0)
            left = value * 1024;
        if (strcmp(name, "MemTotal:") == 0)
            total = value * 1024;
    }
    fclose(f);
    size_text(texts[0], sizeof(texts[0]), total);
    size_text(texts[1], sizeof(texts[1]), total - left);
    size_text(texts[2], sizeof(texts[2]), left);
    printf("%10s %10s %10s\n%10s %10s %10s\n", "TOTAL", "USED", "FREE",
           texts[0], texts[1], texts[2]);
    return 0;
}
