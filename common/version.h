// common/version.h : le numéro de version de denyx
//
// Affiché par le chargeur, par le noyau au démarrage, dans /proc/version et par
// « uname -r ». Trois nombres, MAJEUR.MINEUR.CORRECTIF :
//   - CORRECTIF quand on corrige seulement ce qui ne marchait pas ;
//   - MINEUR quand on ajoute quelque chose (un pilote, des programmes...) ;
//   - MAJEUR quand ce qui marchait avant doit changer (0 : pas encore stable).
// Pour changer de version, il suffit de changer ce nombre puis de relancer make.
#ifndef VERSION_H
#define VERSION_H

#define DENYX_VERSION "0.1.0"

#endif
