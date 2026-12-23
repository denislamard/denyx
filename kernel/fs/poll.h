// kernel/fs/poll.h : attendre plusieurs fichiers ouverts à la fois
//
// read n'attend qu'un seul fichier. Un programme comme ssh doit pourtant surveiller
// le clavier et le réseau en même temps : il donne la liste de ce qu'il surveille, et
// dort jusqu'à ce que l'un d'eux ait quelque chose pour lui.
#ifndef POLL_H
#define POLL_H

#include "fs/file.h"

// Quelque chose vient de changer quelque part : une touche tapée, des octets arrivés
// dans un tube ou sur une socket... Ceux qui attendent regardent de nouveau leur liste.
// Peut être appelée avec n'importe quel verrou pris, et dans une interruption.
void poll_notify(void);

// Remplit `result` pour chaque entrée et renvoie combien en ont un qui n'est pas nul.
// S'il n'y en a aucune, attend qu'il y en ait une, pendant `ms` millisecondes au plus :
// 0 = ne pas attendre, négatif = sans limite. Renvoie 0 si rien n'est venu à temps, ou
// ERROR_INTERRUPTED si un signal est arrivé.
int poll_files(struct file_table *t, struct poll_entry *entries, int count, int64_t ms);

#endif
