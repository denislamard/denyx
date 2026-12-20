# os-fi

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
| `common/bootinfo.h` | ce que le chargeur transmet au noyau |
| `usb/` | fabrique l'image disque et l'écrit sur une clé |
| `docs/` | le plan du noyau |
| `qemu/` | démarrage et tests dans QEMU |

Pour ajouter une brique : créer son dossier avec un `makefile` qui inclut
`../common.mk`, puis l'inscrire dans `MODULES` du makefile maître.

| Commande | Effet |
|---|---|
| `make`, `make boot` | construit tout, ou une seule brique |
| `make V=1` | montre les commandes complètes au lieu des lignes courtes |
| `make run`, `make test` | démarre dans QEMU sur le dossier `build/esp` |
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
| `make image` | fabrique `build/os-fi.img` (GPT + partition EFI en FAT32) |
| `make usb DEV=/dev/sdX` | écrit l'image sur une clé USB, après vérifications |
| `make run-image`, `make test-image` | démarre dans QEMU sur l'image, vue comme une clé USB |
| `make clean` | efface `build/` |

Outils nécessaires : `clang-18`, `gcc`, `nasm`, `ld` (binutils), `qemu-system-x86_64`, `python3`, `mkfs.fat`
(dosfstools), `sfdisk`, paquet `ovmf`.

## Étape 2 : le noyau (en cours)

Fait : la console (texte à l'écran, `kprintf`), les exceptions, l'APIC, le
timer, la mémoire (pages, tables de pages, `kmalloc`), le réveil de tous les
processeurs, l'ordonnanceur (threads, préemption, files d'attente) et le clavier
français, en PS/2 ou en USB (xHCI).

Dans l'invite `os-fi>`, la commande `usb` montre ce qui est branché.

Quand le noyau plante, il affiche l'adresse fautive (RIP). Pour retrouver la
ligne de code :
`addr2line -e build/esp/OSFI/KERNEL.ELF ffffffff80001908`

Les briques, leur ordre et le choix du ramdisk sont décrits dans
[docs/kernel-plan.md](docs/kernel-plan.md).

## Démarrer un vrai PC

Essais du 20 décembre 2026, depuis une clé USB, sur deux PC. La console, les
interruptions, la mémoire, tous les processeurs et l'ordonnanceur marchent sur
les deux. Le clavier marche sur le portable, pas sur le PC de bureau : le sien
est en USB, et il n'y a pas de contrôleur PS/2 (la table FADT n'en déclare
aucun et le port 0x64 donne 0xff). Le pilote USB écrit depuis pour lui reste à
essayer.

| | PC portable | PC de bureau |
|---|---|---|
| Écran | 1920 x 1080, BGRX, à l'adresse `0x4000000000` (256 Go) | 1024 x 768, BGRX |
| Mémoire libre | 15.65 GB | 63.52 GB |
| Processeurs | 12, numéros d'APIC 0 1 8 9 16 18 20 22 24 26 28 30 | 24, numéros d'APIC de 0 à 88, non contigus |
| APIC | mode xAPIC, 1 I/O APIC | mode x2APIC, 1 I/O APIC |
| Clavier | intégré, en PS/2 : marche | USB : pilote à essayer |
| Horloges | HPET à 19.2 MHz, timer de l'APIC à 2.4 MHz | les mêmes |
| Vérification du timer | 50 battements en 500 ms, pour 50 attendus | 125 pour 125 attendus (timer à 250 Hz) |

Il faut un PC 64 bits avec un firmware UEFI. Le chargeur n'écrit sur aucun
disque : il lance le noyau, qui affiche son rapport et s'arrête.

### 1. Préparer la clé USB

**Attention : cette méthode efface toute la clé.** Se tromper de nom efface un
autre disque, définitivement.

1. `make test-image` fabrique l'image et vérifie qu'elle démarre.
2. Brancher la clé, puis `make usb` : sans `DEV`, la commande affiche seulement
   les disques USB.
3. `make usb DEV=/dev/sdX`, en remplaçant `sdX` par le nom de la clé (le disque
   entier, pas `sdX1`).

`make usb` refuse un disque qui n'est pas en USB ou que le système utilise,
montre ce qu'il va effacer et demande de retaper le nom du disque. Un disque
dur externe USB passe ces contrôles : bien lire la taille et le modèle.

L'image à écrire est `build/os-fi.img`. `build/usb/partition-fat32.tmp` n'est
qu'une étape de fabrication : la partition FAT32, sans la table GPT.

Sans rien effacer : si la clé est déjà en FAT32 et n'a pas de fichier
`EFI/BOOT/BOOTX64.EFI`, il suffit en général d'y copier les dossiers `EFI` et
`OSFI` de `build/esp`. C'est aussi la façon de mettre à jour une clé os-fi.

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
son rapport, qui finit par « KERNEL STARTED » et une invite, `os-fi>`. Taper
`help` donne les commandes. Sans clavier PS/2, un compteur « uptime » avance à la
place. Pour sortir, appui long sur le bouton
d'alimentation, puis retirer la clé.
