// user/tcc/denyx.c : le seul réglage que config.h ne permet pas
//
// Sous Linux, un programme emprunte en général ses bibliothèques au système au moment
// où il démarre (des fichiers .so), et tcc fabrique ce genre de programme si on ne lui
// dit rien. denyx ne connaît que les programmes « statiques », qui contiennent tout
// leur code : il faudrait taper « tcc -static » à chaque fois.
//
// Plutôt que de modifier les sources de TinyCC, le makefile compile tinycc/tcc.c avec
// -Dtcc_new=denyx_tcc_new : son main() appelle alors la fonction ci-dessous au lieu de
// tcc_new(). Elle crée le compilateur comme d'habitude, puis lui donne l'option, par
// les fonctions publiques de TinyCC (tinycc/libtcc.h).
#include "libtcc.h"

TCCState *denyx_tcc_new(void)
{
    TCCState *s = tcc_new();
    if (s)
        tcc_set_options(s, "-static");
    return s;
}
