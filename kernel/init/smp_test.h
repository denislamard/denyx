// kernel/init/smp_test.h : vérifier le travail à plusieurs processeurs
#ifndef SMP_TEST_H
#define SMP_TEST_H

// Se lance si QEMU le demande (make test-smp), sinon ne fait rien
void smp_test(void);

#endif
