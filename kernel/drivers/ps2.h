// kernel/drivers/ps2.h : le contrôleur PS/2, auquel le clavier est relié
#ifndef PS2_H
#define PS2_H

// Prépare le contrôleur et le clavier, et affiche ce qu'il trouve. Il faut
// l'ordonnanceur. Renvoie 0 s'il n'y a pas de contrôleur. Les touches vont
// ensuite dans drivers/keyboard.c.
int ps2_init(void);

#endif
