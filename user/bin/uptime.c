// uptime : depuis quand le PC est démarré
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <denyx/text.h>

int main(void)
{
    long seconds;
    char line[64];
    FILE *f = fopen("/proc/uptime", "r");
    if (!f || !fgets(line, sizeof(line), f) || sscanf(line, "%ld", &seconds) != 1)
        return complain("uptime", "/proc/uptime", f ? EIO : errno);
    fclose(f);
    time_t now = time(0);
    struct tm *t = localtime(&now);
    printf("%02d:%02d:%02d, up ", t->tm_hour, t->tm_min, t->tm_sec);
    if (seconds >= 86400)
        printf("%ld day%s, ", seconds / 86400, seconds >= 2 * 86400 ? "s" : "");
    printf("%ld:%02ld:%02ld\n", seconds / 3600 % 24, seconds / 60 % 60, seconds % 60);
    return 0;
}
