// libc/src/float_format.h : float_format, l'écriture exacte des nombres à virgule de
// musl (voir float_format.c), utilisée par printf
#ifndef FLOAT_FORMAT_H
#define FLOAT_FORMAT_H

#include <stddef.h>

// Où écrire : put(context, texte, longueur) reçoit le résultat par morceaux
struct float_output {
    void (*put)(void *context, const char *text, size_t length);
    void *context;
};

// Les options, comme dans musl : un bit par caractère du format
#define ALT_FORM   (1U<<('#'-' '))
#define ZERO_PAD   (1U<<('0'-' '))
#define LEFT_ADJ   (1U<<('-'-' '))
#define PAD_POS    (1U<<(' '-' '))
#define MARK_POS   (1U<<('+'-' '))

// Rend le nombre de caractères écrits
int float_format(struct float_output *f, long double y, int w, int p, int fl, int t);

#endif
