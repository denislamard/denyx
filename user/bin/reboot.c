// reboot : redémarre le PC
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
        fprintf(stderr, "usage: reboot [-f]   (-f: without stopping the services first)\n");
        return 2;
    }
    if (!force && ask_init("reboot", "now") == 0)
        sleep_ms(8000);                 // init nous arrête avec les autres
    else if (!force && errno == EPERM)
        return complain("reboot", "only root and the group admin can", errno);
    power(POWER_REBOOT);
    if (errno == EINVAL)
        fprintf(stderr, "reboot: this PC does not say how\n");
    else
        complain("reboot", "kernel", errno);
    return 1;
}
