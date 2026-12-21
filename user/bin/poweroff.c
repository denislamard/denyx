// poweroff : éteint le PC
//
// C'est init qui le fait, après avoir arrêté les services. S'il ne répond pas, ou
// avec -f, on le demande directement au noyau, qui met quand même les disques à jour.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <denyx/system.h>
#include <denyx/text.h>

int main(int argc, char **argv)
{
    int force = argc > 1 && strcmp(argv[1], "-f") == 0;
    if (argc > 1 + force) {
        fprintf(stderr, "usage: poweroff [-f]   (-f: without stopping the services first)\n");
        return 2;
    }
    if (!force && ask_init("poweroff", "now") == 0)
        sleep_ms(8000);                 // init nous arrête avec les autres
    else if (!force && errno == EPERM)
        return complain("poweroff", "only root and the group admin can", errno);
    power(POWER_OFF);
    if (errno == EINVAL)
        fprintf(stderr, "poweroff: this PC does not say how\n");
    else
        complain("poweroff", "kernel", errno);
    return 1;
}
