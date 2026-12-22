// locale.h : la langue et les habitudes du pays (virgule ou point, monnaie...)
//
// denyx n'en connaît qu'une : « C », celle de la norme. Le séparateur décimal y est le
// point, et rien ne sépare les milliers. setlocale accepte donc "C", "POSIX" et "" (celle
// de l'utilisateur, qui est aussi « C »), et refuse les autres en rendant 0.
#ifndef _LOCALE_H
#define _LOCALE_H

#include <stddef.h>

#define LC_CTYPE    0           // les caractères : lettres, majuscules...
#define LC_NUMERIC  1           // l'écriture des nombres
#define LC_TIME     2           // celle des dates
#define LC_COLLATE  3           // l'ordre alphabétique (strcoll)
#define LC_MONETARY 4           // la monnaie
#define LC_MESSAGES 5           // la langue des messages
#define LC_ALL      6           // toutes

struct lconv {
    char *decimal_point;        // "."
    char *thousands_sep;        // ""
    char *grouping;
    char *int_curr_symbol;
    char *currency_symbol;
    char *mon_decimal_point;
    char *mon_thousands_sep;
    char *mon_grouping;
    char *positive_sign;
    char *negative_sign;
    char int_frac_digits;
    char frac_digits;
    char p_cs_precedes;
    char p_sep_by_space;
    char n_cs_precedes;
    char n_sep_by_space;
    char p_sign_posn;
    char n_sign_posn;
    char int_p_cs_precedes;
    char int_p_sep_by_space;
    char int_n_cs_precedes;
    char int_n_sep_by_space;
    char int_p_sign_posn;
    char int_n_sign_posn;
};

char *setlocale(int category, const char *name);    // name = 0 : la locale actuelle
struct lconv *localeconv(void);

#endif
