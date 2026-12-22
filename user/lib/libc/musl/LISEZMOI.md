# musl : math.h et fenv.h

Ce dossier contient une partie de **musl 1.2.5** (https://musl.libc.org), une libc
complète pour Linux. Ses fonctions mathématiques sont précises (le plus souvent au
dernier bit près) et écrites en C portable. Plutôt que de les réécrire, denyx les reprend.

- Archive : `musl-1.2.5.tar.gz`, sha256
  `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`.
- Licence : MIT, dans `COPYRIGHT`. Elle demande seulement de garder ce texte avec le code.
  Certains fichiers viennent de FreeBSD ou de Sun (« Copyright (C) 1993 by Sun
  Microsystems »), sous des licences tout aussi libres : leur en-tête le dit.

## Ce qui est repris, sans rien changer

| Dossier | Contenu |
|---|---|
| `src/math/` | sin, cos, exp, log, pow, sqrt... en float, double et long double |
| `src/math/x86_64/` | les versions propres à x86-64 : sqrt avec l'instruction `sqrtsd`, et des long double avec les instructions x87 (`.s`) |
| `src/fenv/` | fenv.h : les exceptions et le sens de l'arrondi (`x86_64/fenv.s`) |
| `src/internal/libm.h` | les outils communs à ces fichiers |
| `arch/generic/fp_arch.h` | une variante de libm.h, pour x86-64 |

Comme dans musl, un fichier de `x86_64/` remplace celui du même nom dans le dossier
au-dessus.

## Ce qui est à denyx

- `denyx/features.h` et `denyx/atomic.h` : les quelques mots que ces fichiers prennent
  ailleurs dans musl (`hidden`, `weak_alias`, `a_clz_64`).
- `../include/math.h` et `../include/fenv.h` : ceux de musl, adaptés (voir leur en-tête).
- Le makefile de la libc compile tout cela dans `libc.a`, avec les options de musl.

## Les erreurs

Comme dans musl, les fonctions ne changent pas `errno` : `log(0)` rend `-HUGE_VAL` et
note « division par zéro » dans le processeur. Un programme le lit avec
`fetestexcept(FE_DIVBYZERO)`. `math_errhandling` vaut `MATH_ERREXCEPT` pour le dire.

## Mettre à jour

Télécharger la nouvelle version, recopier les mêmes dossiers à la place de ceux-ci, et
relancer `make test-libc` et `make test-tcc`.
