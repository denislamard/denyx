// kernel/drivers/fw_cfg.h : lire une option donnée à QEMU
#ifndef FW_CFG_H
#define FW_CFG_H

// Lit l'option `name` (-fw_cfg name=...,string=...) dans `value`, sur `size`
// octets au plus, 0 final compris. Renvoie 0 hors de QEMU ou si elle manque.
int fw_cfg_read(const char *name, char *value, int size);

#endif
