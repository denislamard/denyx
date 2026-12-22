// kernel/drivers/wifi/mt7902.h : la carte Wi-Fi MediaTek MT7902
#ifndef MT7902_H
#define MT7902_H

// Cherche la carte, lui charge son firmware et attend qu'il réponde, puis cherche
// les réseaux Wi-Fi et les affiche. Affiche chaque étape. Renvoie le nombre de
// cartes dont le firmware tourne (0 ou 1).
// À appeler une fois « / » installé : le firmware est fait de deux fichiers de
// /lib/firmware/mediatek.
int mt7902_init(void);

#endif
