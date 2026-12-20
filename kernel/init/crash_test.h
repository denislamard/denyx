// kernel/init/crash_test.h : planter exprès, pour tester les exceptions
#ifndef CRASH_TEST_H
#define CRASH_TEST_H

// Plante si QEMU le demande (make run CRASH=pf), sinon ne fait rien
void crash_test(void);

#endif
