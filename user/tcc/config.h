// user/tcc/config.h : les réglages de TinyCC pour denyx
//
// Les sources de TinyCC incluent toutes "config.h". D'habitude, son script « configure »
// l'écrit en examinant la machine ; ici il est écrit à la main, une fois pour toutes.
// Les réglages possibles sont au début de tinycc/tcc.h.
#define TCC_VERSION "0.9.28rc"

// Le processeur visé. Le format des programmes (ELF) et les conventions d'appel sont
// ceux de Linux sur x86-64, que denyx a repris tels quels.
#define TCC_TARGET_X86_64 1

// Le dossier de tcc : sa petite bibliothèque libtcc1.a, et ses en-têtes dans include/
// (stdarg.h, stddef.h... ceux qui dépendent du compilateur, pas du système).
// Le reste se déduit de CONFIG_SYSROOT (vide dans denyx) :
//   les en-têtes         /usr/lib/tcc/include, /usr/local/include, /usr/include
//   les bibliothèques    /usr/lib/tcc, /usr/lib, /lib, /usr/local/lib
//   crt1.o, crti.o, crtn.o    /usr/lib
// Le makefile change ces deux réglages pour le tcc qui tourne sous Linux.
#ifndef CONFIG_TCCDIR
#define CONFIG_TCCDIR "/usr/lib/tcc"
#endif

// denyx n'a pas de bibliothèques partagées (.so) : tcc ne peut pas en ouvrir une
// pendant qu'il tourne (dlopen), ce qui ne sert qu'à « tcc -run » (lancer le programme
// sans l'écrire sur le disque, ce qui ne marche pas encore dans denyx : voir le makefile)
#define CONFIG_TCC_STATIC 1

// Pas de threads : inutile de protéger le compilateur contre lui-même
#define CONFIG_TCC_SEMLOCK 0

// Deux aides au débogage de tcc (« -bt » montre où un programme a planté, « -b »
// surveille ses tableaux). Elles demandent au système plus que denyx ne sait faire.
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCC_BCHECK 0

// Les définitions de départ de tcc (__SIZE_TYPE__, __builtin_va_list...) sont lues à
// chaque compilation dans /usr/lib/tcc/include/tccdefs.h. Avec 1, elles seraient
// rangées dans le programme tcc, ce qui demande un outil de plus pour le construire.
#define CONFIG_TCC_PREDEFS 0
