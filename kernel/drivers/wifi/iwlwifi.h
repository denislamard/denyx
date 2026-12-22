// kernel/drivers/wifi/iwlwifi.h : la carte Wi-Fi Intel BE200
#ifndef IWLWIFI_H
#define IWLWIFI_H

// Cherche la carte, lui donne son microcode et attend qu'il réponde. Affiche chaque
// étape. Renvoie le nombre de cartes dont le microcode tourne (0 ou 1).
// À appeler une fois « / » installé : le microcode est un fichier de /lib/firmware.
int iwlwifi_init(void);

#endif
