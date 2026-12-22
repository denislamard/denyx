// limits.h : les plus grandes valeurs des types, et quelques limites du système
#ifndef _LIMITS_H
#define _LIMITS_H

#define CHAR_BIT    8
#define SCHAR_MIN   (-128)
#define SCHAR_MAX   127
#define UCHAR_MAX   255
#define CHAR_MIN    SCHAR_MIN               // char a un signe sur x86-64
#define CHAR_MAX    SCHAR_MAX
#define SHRT_MIN    (-32768)
#define SHRT_MAX    32767
#define USHRT_MAX   65535
#define INT_MIN     (-INT_MAX - 1)
#define INT_MAX     2147483647
#define UINT_MAX    4294967295U
#define LONG_MIN    (-LONG_MAX - 1L)
#define LONG_MAX    9223372036854775807L
#define ULONG_MAX   18446744073709551615UL
#define LLONG_MIN   (-LLONG_MAX - 1LL)
#define LLONG_MAX   9223372036854775807LL
#define ULLONG_MAX  18446744073709551615ULL
#define SSIZE_MAX   LONG_MAX

// Celles de denyx : voir common/syscall.h
#define PATH_MAX    512                     // un chemin entier, 0 final compris
#define NAME_MAX    255                     // un nom de fichier, sans le 0 final
#define NGROUPS_MAX 16                      // groupes en plus du principal
#define PIPE_BUF    4096                    // écrit d'un seul morceau dans un tube

#endif
