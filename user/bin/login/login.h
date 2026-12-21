// user/bin/login/login.h : ce que partagent les fichiers de login
#ifndef LOGIN_H
#define LOGIN_H

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <denyx/system.h>
#include <denyx/text.h>
#include <denyx/users.h>

// Lit une ligne au clavier. Renvoie 0 si elle est vide ou trop longue.
int read_answer(const char *question, char *answer, size_t size);

// setup.c : le premier démarrage
int is_first_start(void);
int set_up(struct user *u);             // crée le compte, u est celui qui entre ensuite

// welcome.c : l'accueil après la connexion (processeur, mémoire, réseau...)
void welcome(const struct user *u);

#endif
