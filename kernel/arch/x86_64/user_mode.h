// kernel/arch/x86_64/user_mode.h : ce que le processeur fait pour le ring 3
//
// Le processeur a des niveaux de droits. Le noyau est en ring 0 et peut tout. Un
// programme est en ring 3 : les instructions dangereuses et les pages du noyau lui
// sont interdites. Il n'en sort que par une interruption, une faute, ou
// l'instruction « syscall ».
#ifndef USER_MODE_H
#define USER_MODE_H

#include "arch/x86_64/interrupts.h"

#define FPU_SIZE 512

// À faire sur chaque processeur
void user_mode_init_cpu(void);

// Ce que le processeur sait faire de plus contre les erreurs du noyau
extern int user_mode_smep;          // ne jamais exécuter une page d'un programme
extern int user_mode_smap;          // ne jamais la lire ni l'écrire directement

// Remet SMAP en service : un programme peut le couper avant d'être interrompu
void user_mode_protect(void);

// entry.asm : passe en ring 3, dans l'état décrit par f. On ne revient pas.
__attribute__((noreturn)) void user_enter(struct interrupt_frame *f);

// Les registres de calcul (x87 et SSE). L'adresse est un multiple de 16.
void fpu_reset(void *area);
static inline void fpu_save(void *area)
{
    __asm__ volatile ("fxsaveq (%0)" : : "r"(area) : "memory");
}
static inline void fpu_restore(const void *area)
{
    __asm__ volatile ("fxrstorq (%0)" : : "r"(area) : "memory");
}

#endif
