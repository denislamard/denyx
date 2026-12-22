// libgen.h : couper un chemin en dossier et nom
//   basename("/usr/bin/ls") = "ls"     dirname("/usr/bin/ls") = "/usr/bin"
// Les deux peuvent modifier le texte qu'on leur donne.
#ifndef _LIBGEN_H
#define _LIBGEN_H

char *basename(char *path);
char *dirname(char *path);

#endif
