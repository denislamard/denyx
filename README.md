# denyx

Un système d'exploitation écrit de zéro, qui démarre uniquement en UEFI.

## Étape 1 : le chargeur UEFI

Le firmware lance `\EFI\BOOT\BOOTX64.EFI` (brique `boot`), qui :

1. récupère l'écran (GOP), les tables ACPI et la carte mémoire ;
2. crée les tables de pages : toute la RAM à l'identique, le noyau à
   `0xFFFFFFFF80000000` avec des droits par segment ;
3. lit `\OSFI\KERNEL.ELF`, le vérifie et le place en mémoire ;
4. congédie le firmware (`ExitBootServices`), charge sa GDT et saute au noyau,
   en lui passant une `struct boot_info` dans RDI.

En cas d'erreur, il l'explique à l'écran et attend une touche.

Le noyau (brique `kernel`) vérifie ce qu'il a reçu, puis l'affiche à l'écran et
sur le port série.

| Fichier | Rôle |
|---|---|
| `makefile` | le maître : appelle les briques, ne compile rien |
| `common.mk` | les chemins partagés par tous les makefiles |
| `boot/` | brique : le chargeur UEFI, à lire en partant de `main.c` |
| `kernel/` | brique : le noyau, rangé en sous-dossiers |
| `libc/` | brique : la bibliothèque C, compilée en `build/libc/lib/libc.a` |
| `ssl/` | brique : BearSSL, le chiffrement de https, compilé en `build/ssl/libbearssl.a` |
| `user/` | brique : les programmes de `/bin`, liés à `libc.a` |
| `rootfs/` | brique : la racine du système (`/etc`, `/home`...), complétée par `/bin` |
| `common/` | ce que deux briques partagent : `bootinfo.h`, appels système, erreurs, version |
| `usbkey/` | fabrique l'image disque et l'écrit sur une clé |
| `docs/` | le plan du noyau |
| `qemu/` | démarrage et tests dans QEMU |

Le numéro de version de denyx est dans `common/version.h`, sur une seule ligne
(`#define DENYX_VERSION "0.1.0"`). Il suffit de le changer et de relancer `make` : le
chargeur, le noyau (« KERNEL STARTED, denyx 0.1.0 »), l'écran du premier démarrage,
`/proc/version` et `uname -r` montrent le nouveau.

Pour ajouter une brique : créer son dossier avec un `makefile` qui inclut
`../common.mk`, puis l'inscrire dans `MODULES` du makefile maître.

| Commande | Effet |
|---|---|
| `make`, `make boot` | construit tout, ou une seule brique |
| `make V=1` | montre les commandes complètes au lieu des lignes courtes |
| `make run`, `make test` | démarre dans QEMU sur l'image, vue comme une clé USB |
| `make run LOGIN=root` | entre directement, sans demander de mot de passe, sous QEMU seulement |
| `make run CPUS=8` | change le nombre de processeurs, sous QEMU seulement (réglage `CPUS` de `qemu/makefile`) |
| `make run RES=1920x1080` | change la résolution, sous QEMU seulement (1280x800 par défaut) |
| `make test-crash` | provoque des plantages et vérifie le rapport du noyau |
| `make run CRASH=pf` | fait planter le noyau exprès, pour voir le rapport (aussi `ro nx gp de ud df null so ap`) |
| `make test-memory` | le noyau remplit, vérifie et libère toute sa mémoire, trois fois |
| `make test-smp` | 8 processeurs affichent, comptent et demandent de la mémoire en même temps |
| `make test-sched` | des threads se partagent les processeurs, dorment, s'attendent et se terminent |
| `make test-keyboard` | tape une phrase au clavier et vérifie que le noyau la lit |
| `make test-usb-keyboard` | la même phrase sur un clavier USB, derrière un hub |
| `make test-usb-hotplug` | branche et débranche des claviers USB |
| `make test-no-keyboard` | démarre sans clavier PS/2 |
| `make test-files` | crée, écrit, lit et efface des fichiers, à plusieurs threads |
| `make test-shell` | tape des commandes dans le shell, avec des tubes |
| `make test-shell-language` | deux cents commandes du shell et de `/bin`, en mémoire puis sur le disque |
| `make test-poweroff`, `make test-reboot` | éteint et redémarre, puis Linux vérifie la partition |
| `make test-edit` | corrige une ligne avec Tab et les flèches, puis la reprend dans l'historique |
| `make test-edit-file` | tape un texte dans `edit`, l'enregistre, puis Linux le relit |
| `make test-less`, `make test-top` | cherche un mot dans `less`, suspend et reprend `top` |
| `make test-consoles` | deux programmes à la fois, chacun sur sa console, avec Alt+F2 |
| `make test-jobs` | suspend un programme avec Ctrl+Z, puis le reprend |
| `make test-login` | crée un compte comme au premier démarrage, sort et rentre |
| `make test-init` | init lance, relance et arrête des services |
| `make test-user` | un programme fait tout ce qui est interdit : le noyau doit tenir |
| `make test-libc` | la libc : printf, strtol, qsort, sscanf, FILE, les dates... |
| `make test-network` | DHCP, ping, UDP et TCP, en local et vers un petit serveur sur le PC |
| `make test-usb-network` | un téléphone en partage de connexion USB : ping, puis débranché |
| `make test-usb-disk` | lit toute une clé USB et vérifie les données |
| `make test-usb-late` | la clé apparaît tard : le noyau doit l'attendre |
| `make test-ext2` | écrit des fichiers sur la partition système, puis Linux la vérifie |
| `make test-no-root` | sans partition système, la console de secours doit répondre |
| `make image` | fabrique `build/denyx.img` : les deux partitions décrites plus bas |
| `make usb DEV=/dev/sdX` | écrit l'image sur une clé USB, après vérifications |
| `make clean` | efface `build/` |

Outils nécessaires : `clang-18`, `gcc`, `nasm`, `ld` (binutils), `qemu-system-x86_64`, `python3`, `mkfs.fat`
(dosfstools), `sfdisk`, paquet `ovmf`.

## Étape 2 : le noyau (en cours)

Fait : la console (texte à l'écran, `kprintf`), les exceptions, l'APIC, le
timer, la mémoire (pages, tables de pages, `kmalloc`), le réveil de tous les
processeurs, l'ordonnanceur (threads, préemption, files d'attente) et le clavier
français, en PS/2 ou en USB (xHCI), les fichiers, les processus, les appels
système et le réseau (TCP/IP, par une carte Intel ou un téléphone en USB).

Le noyau lance `/bin/init`, le processus 1, qui lance à son tour `/bin/login` et les
autres services. `login` demande un nom et un mot de passe, puis lance le shell. Ce qui
touche au matériel reste dans le noyau : `kernel usb`, `kernel disks`, et
`kernel help` pour la liste. Après `exit`, on revient
à `login`. `service stop shell` arrête tous les services et donne la
console de secours du noyau (`kernel>`), d'où `init` relance le tout. On y arrive
aussi si le shell ne démarre pas.

### Les utilisateurs et les droits

Au premier démarrage, denyx demande ton nom et un mot de passe, à taper deux fois. Il
crée ce compte, et donne le même mot de passe à `root`, qui peut tout. Les fois
suivantes, il suffit d'entrer ce nom et ce mot de passe. `passwd` les change ensuite
séparément. Le nom s'écrit en minuscules, sans accent ni espace.

`make usb` refait une clé neuve : la question revient donc. C'est aussi le cas de
`make run` quand l'image a changé ; `make run LOGIN=root` l'évite.

| Taper | Effet |
|---|---|
| `su`, `su anne` | devient root, ou anne, jusqu'à `exit` |
| `su -c 'commande'` | lance une seule commande au nom de root |
| `passwd` | change son mot de passe ; root peut changer celui des autres |
| `adduser anne`, `adduser -d anne` | crée un compte, le retire (ses fichiers restent) |
| `id`, `whoami` | qui on est, et ses groupes |
| `chmod 640 f`, `chmod u+x f` | change les droits d'un fichier (`-R` : tout un dossier) |
| `chown anne:anne f` | donne un fichier ; réservé à root |
| `ln ancien nouveau` | un second nom pour le même fichier |
| `umask 027` | les droits retirés aux fichiers qu'on va créer |

`ls -l` montre les droits, le propriétaire et le groupe. Dans `rwxr-x---`, les trois
premières lettres valent pour le propriétaire, les trois suivantes pour le groupe, et
les dernières pour tous les autres. Un script se lance par son nom après
`chmod +x script`.

Les comptes sont dans `/etc/passwd` et `/etc/group`. Les mots de passe sont dans
`/etc/shadow`, que seul root peut lire. Ils n'y sont pas écrits en clair : on garde
le résultat d'un calcul (SHA-256, 5000 tours) qu'on ne sait pas remonter. `passwd`
et `su` sont « setuid » (le `s` de `ls -l /bin/su`) : ils agissent au nom de root,
quel que soit celui qui les lance, et vérifient eux-mêmes ce qu'il peut faire.

Les membres du groupe `admin`, comme ce premier utilisateur, peuvent aussi éteindre le PC et agir sur
les services. Dans le projet, `rootfs/rights.conf` dit à qui est chaque fichier du
système.

### Le shell

`help` donne la liste de ses commandes et des programmes.

| Taper | Effet |
|---|---|
| `NOM=valeur`, `$NOM`, `$?` | une variable ; le résultat de la dernière commande (0 = réussi) |
| `export NOM=valeur` | la transmet aux programmes lancés |
| `a && b`, `a \|\| b`, `! a` | `b` si `a` a réussi, si `a` a échoué ; le contraire de `a` |
| `*.txt`, `b?` | tous les fichiers dont le nom correspond |
| `>`, `>>`, `<`, `2>`, `2>&1` | vers ou depuis un fichier ; les erreurs |
| `if a; then b; else c; fi` | aussi sur plusieurs lignes, comme les boucles |
| `for f in *; do echo $f; done` | et `while`, `until`, `break`, `continue` |
| `[ -f nom ]`, `[ $A = oui ]`, `[ $N -lt 5 ]` | des conditions, avec les espaces |
| Ctrl+C, Ctrl+Z, Ctrl+D | arrête, suspend, indique la fin de ce qu'on tape |
| `kill -TERM 12`, `kill -l` | envoie un signal à un processus ; la liste des signaux |
| `trap 'commande' INT` | fait autre chose que s'arrêter quand ce signal arrive |
| `jobs`, `fg %1`, `bg %1`, `kill %1` | les commandes suspendues ou lancées avec `&` |
| flèches, Début, Fin, Tab | corrige la ligne, reprend une ancienne, complète un nom |
| Ctrl+U, Ctrl+K, Ctrl+W, Ctrl+L | efface le début, la fin, un mot, l'écran |

Un script se lance avec `sh fichier mots...` : il les trouve dans `$1`, `$2` et
`"$@"`. `source fichier` l'exécute dans le shell actuel. Au démarrage, le shell lit
`.shrc` dans le dossier de l'utilisateur (`~`), s'il existe : c'est la place des alias.
L'historique est dans `~/.sh_history`. Il manque `$(commande)`, les calculs `$((1+2))` et les fonctions.

### L'écran et les consoles

denyx a six consoles, et `login` attend sur les quatre premières. Chacune a son
contenu, son clavier et son programme : on peut laisser `top` sur l'une et éditer un
fichier sur une autre.

| Touches | Effet |
|---|---|
| Alt+F1 à Alt+F4 | affiche cette console (l'Alt de gauche) |
| Alt+gauche, Alt+droite | la précédente, la suivante |

La première est aussi celle du noyau : le démarrage, l'arrêt et la console de secours
s'y affichent. Pour un shell de plus, ajouter `shell5 console5 /bin/login` dans
`/etc/init.conf`. Une console dont personne ne se sert n'est pas affichée.

Le texte est en UTF-8. La police a 930 caractères : les langues d'Europe, le grec, le
cyrillique, les cadres et quelques symboles. `cat /etc/characters` en montre une
partie, avec les 16 couleurs, le gras et le souligné. Un « ? » en négatif remplace un
caractère absent. Les séquences ANSI comprises sont dans `kernel/console/console.h`.

### Les programmes

Chacun affiche son mode d'emploi quand on se trompe, par exemple avec `tr` seul.

| | |
|---|---|
| Fichiers | `ls` (`-l` : détails, `-a` : cachés), `stat`, `cp`, `mv`, `rm` (`-r`), `mkdir`, `rmdir`, `touch`, `find . -name '*.c'`, `du` (`-h`), `df` |
| Texte | `cat`, `head` et `tail` (`-n 5`, `tail -f` attend la suite), `grep` (`-i -v -n -c -r`), `sort` (`-n -r -u -k 2`), `uniq` (`-c`), `cut -d : -f 1`, `tr a-z A-Z`, `tee`, `wc`, `hexdump` |
| Système | `date`, `uptime`, `free`, `uname`, `lspci` (les périphériques du PC, dont la carte réseau), `lsusb` (ce qui est branché en USB), `env`, `ps`, `kill`, `timeout 5 commande`, `sleep`, `sync`, `clear`, `reboot`, `poweroff` |

`/proc` et `/dev` ne sont sur aucun disque : le noyau fabrique leur contenu.

| | |
|---|---|
| `/proc/12/status`, `maps`, `files`, `cmdline`, `cwd` | un processus : son état, sa mémoire, ses fichiers ouverts, sa commande, son dossier. `/proc/self` est celui qui lit |
| `/dev/null`, `zero`, `full`, `random` | rien, des zéros, un disque toujours plein, du hasard |
| `/dev/tty`, `stdin`, `stdout`, `stderr` | la console et les fichiers déjà ouverts de celui qui s'en sert |

Trois programmes occupent tout l'écran, et le rendent comme il était :

| | |
|---|---|
| `less fichier`, `help \| less` | flèches, Espace et `b` pour se déplacer, `g` et `G` pour le début et la fin, `/` pour chercher, `n` et `N` pour le suivant et le précédent, `q` pour quitter |
| `edit fichier` | Ctrl+S enregistre, Ctrl+Q quitte, Ctrl+Z annule, Ctrl+Y refait. Ctrl+X, Ctrl+C et Ctrl+V coupent, copient et collent une ligne entière. Ctrl+F cherche, Ctrl+N trouve le suivant, Ctrl+G va à une ligne |
| `top` | les processus qui travaillent le plus. Les flèches en choisissent un, `k` l'arrête, `m` trie par mémoire, `c` par processeur, `q` quitte |

Dans `less` et `edit`, chercher un mot en minuscules trouve aussi les majuscules.
100 % dans `top` veut dire un processeur entier.

`date` et `ls -l` suivent le fuseau de `/etc/timezone` (`CET-1CEST` : la France, avec
l'heure d'été). L'horloge du PC doit être en temps universel, comme sous Linux.

`reboot` et `poweroff` arrêtent les services et mettent les disques à jour. Si
`poweroff` ne peut pas éteindre le PC, il le dit, et le bouton suffit alors.

### Le réseau

Au démarrage, chaque carte demande son adresse par DHCP. Sous QEMU, c'est une carte
Intel (`eth0`) : denyx reçoit 10.0.2.15, et 10.0.2.2 est le PC qui fait tourner
QEMU.

Sur un vrai PC, sans câble, on passe par le téléphone : on le branche en USB, puis
sur Android, Paramètres, Réseau et Internet, Point d'accès et partage de connexion,
Partage de connexion via USB. Il apparaît alors comme `usbnet0`, et denyx dit
`usbnet0: address ...` quand il a son adresse. Le débrancher et le rebrancher marche
aussi.

| | |
|---|---|
| `ifconfig` | les cartes, leur adresse et ce qu'elles ont reçu. `ifconfig eth0 dhcp` redemande une adresse, `ifconfig eth0 10.0.2.20/24 gw 10.0.2.2 dns 10.0.2.3` en fixe une (root) |
| `ping 10.0.2.2` | `-c 3` : trois fois seulement. Ctrl+C arrête et fait le compte |
| `host example.com` | l'adresse d'un nom (`/etc/hosts`, puis DNS) |
| `wget https://example.com/` | télécharge en HTTP ou en HTTPS (`-O -` : à l'écran, `-O fichier`). Suit les pages déplacées |
| `nc 10.0.2.2 8000`, `nc -l 5000` | envoie le clavier à un serveur et montre sa réponse, ou attend une connexion. `-u` : en UDP |

Pour essayer `wget` sous QEMU, lancer sur le PC `python3 -m http.server 8000` dans un
dossier, puis dans denyx `wget -O - http://10.0.2.2:8000/`.

HTTPS passe par TLS 1.2, avec la bibliothèque BearSSL (brique `ssl/`, voir
`user/bin/wget/tls.c`). Le certificat du serveur doit être signé par l'une des
autorités de `/etc/ssl/certs/ca-certificates.crt`, copié d'Ubuntu
(`rootfs/etc/ssl/certs/`). Il est aussi vérifié pour le nom demandé et pour la date
du jour : une horloge fausse fait refuser les certificats.

`ping` vers Internet ne marche pas sous QEMU sur un PC Ubuntu ordinaire : QEMU n'a pas
le droit d'y envoyer de ping (`sysctl net.ipv4.ping_group_range`). `ping 10.0.2.2`,
`host` et `wget` marchent.

`/proc/network`, `/proc/arp` et `/proc/sockets` montrent l'état du réseau.

### Les services

Les services sont décrits dans `rootfs/etc/init.conf`, une ligne chacun :

```
# nom     mode      commande
shell     console   /bin/login
shell2    console2  /bin/login
monitor   always    /bin/monitor 10
```

| Mode | Effet |
|---|---|
| `console` | sur la première console, relancé quand il se termine. L'arrêter arrête tout |
| `console2` à `console6` | la même chose sur une autre console ; un seul service sur chacune |
| `always` | en arrière-plan, relancé quand il se termine |
| `once` | en arrière-plan, une seule fois |

Les services en arrière-plan écrivent dans `/run/log/<nom>`. `service` montre leur
état, et `service stop monitor`, `start` ou `restart` agit sur l'un d'eux. Le
fichier est lu au démarrage de denyx, où il est dans `/etc`. Un service
qui échoue cinq fois de suite, aussitôt lancé, n'est plus relancé.

Pour ajouter un programme, créer `user/bin/nom.c` avec une fonction `main` et les
`#include` habituels (`<stdio.h>`, `<string.h>`, `<unistd.h>`...), puis relancer
`make` : il sera dans `/bin/nom`. Un programme en plusieurs fichiers a son dossier,
comme `user/bin/sh/`.

La bibliothèque C est compilée à part, puis chaque programme se lie à elle. Il n'a
besoin que du contenu de `build/libc/` : `include/` (les en-têtes), `lib/libc.a`
(le code) et `lib/crt0.o` (le départ du programme). `nm build/libc/lib/libc.a` en
montre les fonctions.

Elle suit les en-têtes standard, comme sous Linux : `stdio.h` (`FILE`, `printf`
avec `%f`, `fopen`, `getline`, `sscanf`), `stdlib.h` (`malloc`, `strtol`, `qsort`,
`exit`...), `string.h`, `unistd.h`, `fcntl.h`, `errno.h`, `time.h` (`strftime`,
`localtime`), `signal.h`, `dirent.h`, `sys/stat.h`, `sys/wait.h`, `sys/mman.h`,
les sockets (`sys/socket.h`, `netinet/in.h`, `arpa/inet.h`, `netdb.h`), `pwd.h`,
`grp.h`... Une fonction qui échoue rend -1 et met la raison dans `errno`, que
`strerror` ou `perror` mettent en mots. Ce qui est propre à denyx est dans
`<denyx/...>` : `system.h` (clavier, consoles, `sleep_ms`), `text.h`, `screen.h`,
`users.h` et `network.h`.

### Les deux partitions

| Partition | Format | Contenu | Construite depuis |
|---|---|---|---|
| 1, `OSFI-BOOT` | FAT32 | le chargeur et le noyau, pour démarrer | `build/esp/` |
| 2, `OSFI-ROOT` | ext2 | le système : `/bin`, `/etc`, `/home` | `build/rootfs/` |

Dans le projet, `rootfs/` est la racine du système : `rootfs/etc/motd` devient
`/etc/motd`. Pour ajouter un fichier ou un dossier, le poser là et relancer
`make`. `build/rootfs/` montre le résultat complet, avec les programmes dans
`/bin`.

Ce qu'on écrit dans denyx reste sur la clé, sauf dans `/tmp` et `/run`, qui sont
en mémoire. Linux sait lire cette partition, et `sudo` y est nécessaire pour écrire. denyx n'écrit dans aucune autre.
À savoir :

- `make usb` réécrit toute la clé, donc efface aussi `/home`.
- Attendre une seconde après une écriture, ou taper `sync`, avant d'éteindre.
- Si le PC s'éteint pendant une écriture, denyx démarre encore, mais tout est en
  lecture seule, sauf `/tmp` et `/run`. On répare sous Linux, partition démontée,
  avec `sudo e2fsck -f /dev/sdX2`.
- Il faut laisser la clé branchée : le système est dessus.

Avec `make run`, la clé est une copie de l'image, `build/qemu/run.img`. Ce qu'on
y écrit est perdu dès que `make` fabrique une nouvelle image.

Quand le noyau plante, il affiche l'adresse fautive (RIP). Pour retrouver la
ligne de code :
`addr2line -e build/esp/OSFI/KERNEL.ELF ffffffff80001908`
Quand c'est un programme, il est seul arrêté, et le noyau dit où et pourquoi.

Les briques, leur ordre et le contenu de la clé sont décrits dans
[docs/kernel-plan.md](docs/kernel-plan.md).

## Démarrer un vrai PC

Essais du 20 décembre 2026, depuis une clé USB, sur deux PC. La console, les
interruptions, la mémoire, tous les processeurs, l'ordonnanceur et le clavier
marchent sur les deux. Le PC de bureau n'a pas de contrôleur PS/2 (la table FADT
n'en déclare aucun et le port 0x64 donne 0xff) : son clavier passe par le pilote
USB.

| | PC portable | PC de bureau |
|---|---|---|
| Écran | 1920 x 1080, BGRX, à l'adresse `0x4000000000` (256 Go) | 1024 x 768, BGRX |
| Mémoire libre | 15.65 GB | 63.52 GB |
| Processeurs | 12, numéros d'APIC 0 1 8 9 16 18 20 22 24 26 28 30 | 24, numéros d'APIC de 0 à 88, non contigus |
| APIC | mode xAPIC, 1 I/O APIC | mode x2APIC, 1 I/O APIC |
| Clavier | intégré, en PS/2 : marche | USB (`0c45:8509`) : marche |
| Clé USB | `6557:1000`, 8 Go, USB 2 : lue ; écriture à essayer | à essayer |
| Horloges | HPET à 19.2 MHz, timer de l'APIC à 2.4 MHz | les mêmes |
| Vérification du timer | 50 battements en 500 ms, pour 50 attendus | 125 pour 125 attendus (timer à 250 Hz) |

Il faut un PC 64 bits avec un firmware UEFI. Le chargeur n'écrit sur aucun
disque : il lance le noyau, qui affiche son rapport et s'arrête.

### 1. Préparer la clé USB

**Attention : cette méthode efface toute la clé.** Se tromper de nom efface un
autre disque, définitivement.

1. `make test` fabrique l'image et vérifie qu'elle démarre.
2. Brancher la clé, puis `make usb` : sans `DEV`, la commande affiche seulement
   les disques USB.
3. `make usb DEV=/dev/sdX`, en remplaçant `sdX` par le nom de la clé (le disque
   entier, pas `sdX1`).

`make usb` refuse un disque qui n'est pas en USB ou que le système utilise,
montre ce qu'il va effacer et demande de retaper le nom du disque. Un disque
dur externe USB passe ces contrôles : bien lire la taille et le modèle.

L'image à écrire est `build/denyx.img`. Les fichiers de
`build/usbkey/` ne sont que des étapes de fabrication.

Pour mettre à jour une clé denyx sans effacer `/home`, ouvrir ses deux partitions
sous Linux, puis copier :

- le contenu de `build/esp/` sur `OSFI-BOOT` ;
- `build/rootfs/bin/` sur `OSFI-ROOT`, et dans `etc/` les fichiers modifiés, sauf `passwd`,
  `group` et `shadow` : ce sont les comptes de la clé.

### 2. Secure Boot

Avec Secure Boot actif, le firmware refuse un `.EFI` qui n'est pas signé par une
clé qu'il connaît, et le nôtre n'est pas signé. `mokutil --sb-state` donne
l'état sous Linux. S'il est actif, le désactiver dans les réglages du firmware
le temps de l'essai, puis le réactiver. Si Windows est chiffré avec BitLocker,
avoir d'abord sa clé de récupération sous la main. Plus tard, on pourra signer
le chargeur avec notre propre clé (`sbsign`).

### 3. Démarrer

Brancher la clé, allumer le PC et ouvrir le menu de démarrage (souvent F12, F11,
F8, F9 ou Échap selon la marque), puis choisir la clé, entrée « UEFI ».
Les messages du chargeur passent vite, puis le noyau efface l'écran et affiche
son rapport, qui finit par « KERNEL STARTED ». denyx demande ensuite un nom et un mot
de passe. Sans clavier, un compteur « uptime » avance à la place. Pour sortir, appui long sur le bouton
d'alimentation, puis retirer la clé.
