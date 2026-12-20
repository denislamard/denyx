// kernel/init/sched_test.h : vérifier l'ordonnanceur
#ifndef SCHED_TEST_H
#define SCHED_TEST_H

// Lance `count` threads sur la même fonction et attend qu'ils aient fini. Chacun
// reçoit son numéro, de 0 à count - 1.
void run_threads(int count, void (*function)(int number));

// Vérification rapide, à chaque démarrage : des threads qui ne cèdent jamais la
// place avancent-ils tous ? Renvoie 0 sinon.
int sched_check(void);

// Se lance si QEMU le demande (make test-sched), sinon ne fait rien
void sched_test(void);

#endif
