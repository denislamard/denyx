// kernel/drivers/iommu.h : la protection de la mémoire contre les périphériques
#ifndef IOMMU_H
#define IOMMU_H

// Certains firmwares interdisent aux périphériques de lire et d'écrire la
// mémoire, et laissent cette protection en place. Nos pilotes ne savent pas
// encore l'utiliser : on l'arrête. Renvoie le nombre d'unités arrêtées.
int iommu_turn_off(void);

#endif
