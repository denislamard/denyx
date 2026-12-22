// setjmp.h : revenir d'un seul coup à un endroit du programme
//
//   jmp_buf here;
//   if (setjmp(here) == 0) {
//       work();                // quelque part là-dedans, très loin : longjmp(here, 1);
//   } else {
//       ...                    // on arrive ici après le longjmp
//   }
// setjmp note où en est le programme (la pile, et les registres qu'une fonction doit
// rendre intacts) et renvoie 0. Plus tard, longjmp remet tout comme c'était : le
// programme se retrouve à la sortie du même setjmp, qui renvoie cette fois `value`.
// Toutes les fonctions appelées entre les deux sont abandonnées en route.
//
// C'est ainsi qu'un compilateur sort d'une erreur trouvée au fond de l'analyse. La
// fonction qui a appelé setjmp ne doit pas être terminée au moment du longjmp.
#ifndef _SETJMP_H
#define _SETJMP_H

// rbx, rbp, r12 à r15, la pile, et l'adresse où revenir : voir src/setjmp.asm
typedef long jmp_buf[8];

// returns_twice : prévient gcc que la fonction « revient » une deuxième fois
__attribute__((returns_twice)) int setjmp(jmp_buf state);
__attribute__((noreturn)) void longjmp(jmp_buf state, int value);  // value 0 devient 1

#endif
