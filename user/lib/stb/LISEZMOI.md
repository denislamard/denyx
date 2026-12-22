# stb_image : lire les images PNG, JPEG, BMP et GIF

Ce dossier contient **stb_image 2.34**, de Sean Barrett (https://github.com/nothings/stb),
une bibliothèque qui décode les formats d'image courants. Elle tient dans un seul fichier,
`stb_image.h`, et ne demande à la libc que `malloc`, `memcpy` et quelques autres : c'est
ce qui la rend facile à reprendre dans denyx. La commande `img` (`user/bin/img.c`) s'en
sert.

- Origine : `stb_image.h` du dépôt `nothings/stb`, commit
  `1da9ade1e66195252114f5da497f244704a6c58d` (19 novembre 2026), sha256
  `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020`.
- Licence : domaine public, ou MIT au choix, dans `LICENSE`. Le fichier n'est pas modifié.

## S'en servir

Un seul fichier `.c` du programme définit `STB_IMAGE_IMPLEMENTATION` avant d'inclure
`stb_image.h` : le code de la bibliothèque est alors compilé avec lui. Le makefile de
`user/` donne ce dossier à gcc avec `-isystem` : on écrit `#include <stb_image.h>`, et gcc
ne signale pas d'avertissements dans ce code qui n'est pas le nôtre.

Les réglages se font par des `#define` placés avant l'inclusion. Ceux de `img` :

| Réglage | Raison |
|---|---|
| `STBI_ONLY_PNG`, `_JPEG`, `_BMP`, `_GIF` | ne compiler que ces formats |
| `STBI_NO_STDIO` | on lit le fichier nous-mêmes, puis `stbi_load_from_memory` |
| `STBI_NO_THREAD_LOCALS` | denyx n'a pas de variables propres à chaque thread |
| `STBI_FAILURE_USERMSG` | des messages d'erreur faits pour être lus |

## Mettre à jour

Remplacer `stb_image.h` et `LICENSE` par ceux du dépôt, noter ici le commit et le sha256
(`sha256sum stb_image.h`), puis refaire `make test-img`.
