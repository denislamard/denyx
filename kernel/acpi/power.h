// kernel/acpi/power.h : éteindre et redémarrer le PC
#ifndef POWER_H
#define POWER_H

// Envoient d'abord sur les disques tout ce qui ne l'est pas encore. Ne reviennent
// qu'en cas d'échec, avant d'avoir rien arrêté.
int power_off(void);            // ERROR_INVALID : ce PC ne dit pas comment
int power_reboot(void);

#endif
