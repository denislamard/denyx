// kernel/init/prompt.h : la console du noyau, pour dépanner
#ifndef PROMPT_H
#define PROMPT_H

__attribute__((noreturn)) void prompt(void);

// Exécute une de ses commandes. Renvoie 0 si elle n'existe pas.
int prompt_run(const char *line);

#endif
