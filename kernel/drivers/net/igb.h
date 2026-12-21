// kernel/drivers/net/igb.h : la carte réseau Intel 82576, celle de QEMU
#ifndef IGB_H
#define IGB_H

// Cherche les cartes et les ajoute au réseau (eth0, eth1...). Renvoie leur nombre.
int igb_init(void);

#endif
