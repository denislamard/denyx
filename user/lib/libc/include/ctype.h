// ctype.h : la nature d'un caractère ASCII (é et les autres ne sont rien de tout cela)
#ifndef _CTYPE_H
#define _CTYPE_H

int isdigit(int c);             // 0 à 9
int isxdigit(int c);            // 0 à 9, a à f, A à F
int isalpha(int c);             // a à z, A à Z
int isalnum(int c);             // l'un ou l'autre
int isupper(int c);
int islower(int c);
int isspace(int c);             // espace, \t \n \v \f \r
int isblank(int c);             // espace, \t
int ispunct(int c);             // ponctuation : ! " # ...
int isprint(int c);             // affichable, espace compris
int isgraph(int c);             // affichable, sans l'espace
int iscntrl(int c);             // de 0 à 31, et 127
int isascii(int c);
int toupper(int c);
int tolower(int c);

#endif
