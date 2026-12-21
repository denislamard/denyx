// kernel/fs/rights.h : qui a le droit de faire quoi d'un fichier
//
// Chaque fichier a un propriétaire, un groupe, et trois fois trois droits :
//   rwx r-x r--  =  0754     propriétaire, membres du groupe, les autres
// Sur un dossier : r pour en lire la liste, w pour y créer ou y effacer des noms, et x
// pour le traverser.
#ifndef RIGHTS_H
#define RIGHTS_H

#include "fs/vfs.h"

// Pour le programme en cours. Renvoient 0, ou l'erreur à lui donner. `wanted` : RIGHT_...
int rights_check(struct node *n, int wanted);
int rights_check_remove(struct node *directory, struct node *n);    // enlever ce nom
int rights_check_owner(struct node *n);         // à lui, ou à personne si c'est root

// Les appels système du même nom
int rights_set_mode(struct node *n, uint32_t mode);
int rights_set_owner(struct node *n, uint32_t uid, uint32_t gid);   // KEEP_OWNER
int rights_set_time(struct node *n, uint32_t seconds);              // 0 = maintenant

#endif
