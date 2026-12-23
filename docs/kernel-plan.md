# Plan du noyau de denyx

Un noyau de type Unix, simple, qui démarre en UEFI. Ce plan fixe les briques,
leur ordre et la façon de savoir que chacune marche.

## Point de départ (fait)

Le chargeur `BOOTX64.EFI` lance un noyau minimal, sous QEMU et sur un vrai PC
portable. À l'entrée du noyau :

- le processeur est en 64 bits, interruptions coupées ;
- le noyau est à `0xFFFFFFFF80000000`, avec des droits par segment ;
- toute la RAM, et au moins les 4 premiers Go, sont accessibles à leur adresse
  physique ;
- RDI pointe sur `struct boot_info` (`common/bootinfo.h`) : carte mémoire,
  écran, ACPI, position du noyau.

## Les briques

Chaque couche s'appuie sur celle du dessous.

```
┌──────────────────────────────────────────────────────────┐
│  ESPACE UTILISATEUR (ring 3)                             │
│  sh, ls, cat...      libc (printf, malloc → syscalls)    │
└───────────────────────────┬──────────────────────────────┘
                            │ syscall / sysret
┌───────────────────────────▼──────────────────────────────┐
│ 7. APPELS SYSTÈME  read write open fork exec wait brk... │
├──────────────────────────┬───────────────────────────────┤
│ 6. PROCESSUS             │ 5. FICHIERS                   │
│  fork/exec (ELF)         │  descripteurs (fd)            │
│  wait/exit, signaux      │  VFS : open/read/write        │
│  pipes                   │  ext2 · tmpfs · devfs · procfs│
├──────────────────────────┼───────────────────────────────┤
│ 4. ORDONNANCEUR          │ PILOTES                       │
│  threads, context_switch │  console · timer · clavier    │
│  round-robin, verrous    │  USB (clavier, clé)           │
│  files d'attente (sleep) │  (plus tard : disques, réseau)│
├──────────────────────────┴───────────────────────────────┤
│ 3. MÉMOIRE                                               │
│  PMM : pages physiques (depuis la carte mémoire UEFI)    │
│  VMM : tables de pages, 1 espace d'adressage / processus │
│  tas noyau (kmalloc)                                     │
├──────────────────────────────────────────────────────────┤
│ 2. CPU ET INTERRUPTIONS                                  │
│  GDT + TSS · IDT + exceptions (#PF, #GP...)              │
│  APIC + timer (via ACPI/MADT) · SMP, après la mémoire    │
├──────────────────────────────────────────────────────────┤
│ 1. DÉMARRAGE ET CONSOLE                                  │
│  entrée du noyau, lecture de boot_info                   │
│  console texte sur le framebuffer GOP · port série       │
└───────────────────────────▲──────────────────────────────┘
                            │ boot_info (✓ fait)
                    BOOTX64.EFI → firmware UEFI
```

## Tout le système sur la clé USB

La clé a deux partitions, qui ont chacune un seul rôle :

```
   partition 1 : démarrage (FAT32)        partition 2 : système (ext2)
   nom DENYX-BOOT, contenu de build/esp/  nom DENYX-ROOT, contenu de build/rootfs/
 ┌──────────────────────────────┐       ┌──────────────────────────────┐
 │ \EFI\BOOT\BOOTX64.EFI        │       │ /bin    init, sh, ls...      │
 │ \DENYX\KERNEL.ELF            │       │ /etc    init.conf, motd      │
 │                              │       │ /home   les fichiers gardés  │
 └──────────────┬───────────────┘       └──────────────┬───────────────┘
   lue par le firmware, qui ne             lue et écrite par le noyau,
   connaît que la FAT                      avec ses pilotes USB et ext2
```

1. Le firmware lance le chargeur, qui lit le noyau sur la même partition.
2. Le noyau démarre ses pilotes USB, cherche la partition nommée `DENYX-ROOT` (il
   l'attend 15 secondes) et la monte sur `/`.
3. Par-dessus, il installe ce qui n'est pas sur le disque : `/dev`, `/proc`, et
   `/tmp` et `/run`, dont les fichiers sont en mémoire.
4. Il lance `/bin/init`.

Sans partition système, il n'y a aucun programme : le noyau le dit et ouvre sa
console de secours.

Au début du projet, le noyau n'avait pas de pilote USB. Le chargeur lui apportait
tous les fichiers dans une archive, `ROOT.IMG`, copiée en mémoire.

## Les étapes

On ne passe à la suivante que lorsque le critère « Réussi quand » est rempli,
sous QEMU (`make test`) et, dès que l'écran ou le matériel compte, sur le
portable.

### 1. Console (fait, sous QEMU et sur le portable)

- Une police en bitmap, dessinée pixel par pixel dans le framebuffer.
- `kprintf`, qui écrit à l'écran et sur le port série.
- Retour à la ligne et défilement.

**Réussi quand** le noyau affiche le contenu de `boot_info` à l'écran du
portable, qui n'a en général pas de port série.

### 2. CPU et interruptions (fait, sous QEMU et sur le portable)

- GDT du noyau (celle du chargeur est provisoire) et TSS, avec une pile à part
  pour les erreurs graves.
- IDT et traitement des exceptions : nom, adresse fautive, registres.
- Lecture des tables ACPI (MADT), APIC local et I/O APIC.
- Timer de l'APIC, calibré avec le HPET ou, à défaut, le timer ACPI.

Les autres processeurs sont réveillés à l'étape SMP, juste après la mémoire.

**Réussi quand** un accès mémoire interdit affiche un message au lieu de
redémarrer la machine, et qu'un compteur avance au rythme d'une horloge.

### 3. Mémoire (fait, sous QEMU et sur le portable)

- PMM : donner et reprendre des pages de 4 Ko, d'après la carte mémoire. Un
  bitmap retient l'état de chaque page avec un bit.
- VMM : les tables de pages du noyau, puis un espace d'adressage par processus.
- Tas du noyau : `kmalloc` et `kfree`, dans des cases de 16 à 2016 octets.
- Page 0 interdite : l'usage d'un pointeur nul provoque une faute.
- Pile du noyau avec une page interdite dessous, pour détecter un débordement.

L'espace d'adressage du noyau, dans la moitié haute, est le même pour tous les
processus. La moitié basse leur est réservée.

| Adresse | Contenu |
|---|---|
| `0x0000000000000000` | le programme en cours, différent pour chaque processus |
| `0xFFFF800000000000` | toute la mémoire physique, à la suite |
| `0xFFFFFF0000000000` | les piles du noyau |
| `0xFFFFFFFF80000000` | le noyau |

Le noyau n'utilise donc plus une adresse physique telle quelle : il passe par
`phys_to_virt`, ou `vmm_map_physical` pour un périphérique.

À respecter : les zones `MEM_LOADER` contiennent le noyau, sa pile, ses
tables de pages et `boot_info`. Elles ne sont pas libres tant que le noyau s'en
sert. La mémoire sous 1 Mo n'est jamais donnée, car l'étape SMP en aura besoin.

**Réussi quand** un test alloue, remplit, vérifie et libère toute la mémoire
libre, plusieurs fois, sans perdre une page (`make test-memory`). Ce test complet
ne tourne que sous QEMU ; sur le portable, le noyau démarre avec ses propres
tables de pages et sa propre pile.

### SMP : réveiller les autres processeurs (fait, sous QEMU et sur le portable)

Placée entre les étapes 3 et 4 : il faut la mémoire pour donner une pile à
chaque processeur, et l'ordonnanceur sera ainsi conçu dès le départ pour
plusieurs processeurs.

- Un trampoline, copié dans une page sous 1 Mo : un processeur réveillé démarre
  en mode réel 16 bits et doit passer lui-même en 64 bits.
- Réveil de chaque processeur (AP) par son APIC local : INIT, puis SIPI.
- Pour chacun : une pile, une GDT et un TSS, son APIC local et son timer.
- Verrous (spinlocks) pour `kprintf`, les pages, les tables de pages et le tas.
- Quand un processeur plante, il arrête les autres avant d'afficher son rapport.


Sur le portable, la MADT liste 12 processeurs, dont les numéros d'APIC ne se
suivent pas : 0 1 8 9 16 18 20 22 24 26 28 30. Un numéro d'APIC ne peut donc pas
servir d'indice de tableau : chaque processeur a aussi un numéro à nous, de 0 à
11.

**Réussi quand** tous les processeurs listés par la MADT se déclarent réveillés,
que le timer de chacun avance, et que leurs messages ne se
mélangent pas (`make test-smp`).

### 4. Ordonnanceur (fait, sous QEMU et sur le portable)

- Threads du noyau et changement de contexte.
- Tour de rôle (round-robin), déclenché par le timer de chaque processeur.
- Verrous qui endorment et files d'attente, pour dormir en attendant un événement.
- TLB shootdown : une page retirée est oubliée par tous les processeurs.

Les threads prêts attendent dans une seule file, commune à tous les
processeurs. C'est simple et équitable. Une file par processeur irait plus vite
avec beaucoup de processeurs ; on le fera si le besoin se voit.

**Réussi quand** plusieurs threads avancent ensemble, sans jamais se céder la
place volontairement (`make test-sched`, et une vérification courte à chaque
démarrage).

### Pilote : clavier (fait, sous QEMU et sur le portable)

- Clavier PS/2, par l'I/O APIC : il a besoin des étapes 2 et 4.
- Disposition française (AZERTY), avec Maj, Verr. Maj, AltGr et les accents.
- Lecture de lignes (`read_line`), et une petite console dans le noyau. Elle sert
  de secours depuis que `sh` l'a remplacée.

Le clavier intégré du portable est en PS/2, celui du PC de bureau est en USB.

### Pilote : USB et clavier USB (fait, sous QEMU et sur le PC de bureau)

- Bus PCI : trouver les contrôleurs, et recevoir leurs interruptions (MSI).
- xHCI, le contrôleur USB 3 : `drivers/usb/xhci.c`.
- Reconnaître les périphériques, derrière des hubs aussi, et les suivre quand on
  les branche ou débranche : `drivers/usb/usb.c`. La commande `usb` les affiche.
  Un hub USB 3 est deux hubs dans un boîtier, un USB 2 et un USB 3 : les deux sont
  gérés (la moitié USB 3 n'existe pas sous QEMU, elle ne s'essaie que sur un vrai PC).
- Clavier HID, en mode simple (« boot protocol ») : il donne les mêmes codes que
  le PS/2, donc la disposition et la lecture de lignes servent aux deux.

Pas géré : les contrôleurs plus anciens (EHCI et avant), et tout ce qui n'est
pas un clavier ou un disque. La souris et les autres sont reconnues, sans plus.

**Réussi quand** les touches tapées s'affichent à l'écran (`make
test-keyboard`).

### 5. Fichiers (fait sous QEMU, à confirmer sur les deux PC)

- VFS : une interface commune à tous les systèmes de fichiers.
- tmpfs : des fichiers en mémoire, perdus à l'extinction, pour `/tmp` et `/run`.
- devfs dans `/dev` (console, null, zero, disques) et procfs dans `/proc`.
- Descripteurs de fichiers.

**Réussi quand** le noyau liste `/` et affiche un fichier de `/etc`
(`make test-files`).

### Pilote : stockage USB (fait sous QEMU, à confirmer)

- USB Mass Storage, « Bulk-Only Transport », avec des commandes SCSI. L'écriture
  n'est permise que dans une partition nommée `DENYX-ROOT`.
- Les disques et leurs partitions (GPT ou MBR) sont dans `/dev` : `usb0`,
  `usb0p1`...

**Réussi quand** l'empreinte d'une partition lue en entier est celle calculée
sur le PC (`make test-usb-disk`).

### Système de fichiers sur la clé : ext2 (fait sous QEMU, à confirmer)

La partition système, `DENYX-ROOT`, est en ext2.
Les modifications restent en mémoire une demi-seconde au plus, puis partent
ensemble sur la clé. Si le courant est coupé pendant cet envoi, denyx le voit au
démarrage suivant et n'écrit plus, jusqu'à une réparation sous Linux avec
`e2fsck`. Il manque les liens symboliques.

**Réussi quand** Linux relit les fichiers écrits par denyx et qu'`e2fsck` ne trouve
aucune erreur (`make test-ext2`).

ext4 viendra peut-être plus tard : il reprend la même base, mais son journal et
ses sommes de contrôle rendent l'écriture bien plus délicate.

### 6 et 7. Processus et appels système (fait sous QEMU, à confirmer sur les deux PC)

Ces deux briques se construisent ensemble, car un programme en ring 3 ne peut
rien montrer sans appel système. Dans l'ordre :

1. `syscall`/`sysret`, et un programme en ring 3 qui appelle `write` et `exit` ;
2. `exec` : charger un ELF depuis `/bin` ;
3. `fork` et `wait`, puis `open`, `read`, `close`, `brk` ;
4. les pipes, puis les signaux.

Les choix faits :

- **Adresses.** Le noyau vérifie chaque adresse reçue d'un programme, puis la
  traduit lui-même (`proc/memory.c`). Il ne la suit jamais directement : SMEP et
  SMAP, quand le processeur les a, le lui interdisent.
- **fork** ne copie aucune page. Le parent et l'enfant les partagent en lecture seule,
  et la première écriture dans une page en fait une copie (« copy-on-write »). Le
  noyau compte, pour chaque page, combien de processus s'en servent.
- **Zones** (`proc/area.c`) : la mémoire d'un programme est une liste de zones, avec
  leurs droits : le code, les données, le tas, la pile et ce que demande `mmap`
  (mémoire neuve ou fichier, privé ou partagé).
- **Tas et pile** reçoivent leurs pages au premier accès. La pile va jusqu'à 8 Mo,
  le tas jusqu'à 1 Go. Sans mémoire, le programme est arrêté ; 4 Mo restent
  toujours au noyau.
- **Signaux** (`proc/signal.c`) : un signal arrête le programme, sauf s'il l'ignore, le
  retarde, ou a choisi une fonction à appeler. Le noyau pose alors les registres sur
  la pile du programme, saute à cette fonction, puis les reprend. `SIGNAL_KILL` et
  `SIGNAL_STOP` ne se refusent pas.
- **Groupes** : une commande comme `ls | wc` forme un groupe. Celui du premier plan
  a le clavier, et lui seul reçoit Ctrl+C et Ctrl+Z.
- **Environnement** : chaque programme reçoit les variables de celui qui le lance.
- **Registres SSE** : gardés et rendus à chaque changement de programme. AVX est
  interdit.
- **Droits** : chaque processus a un utilisateur et des groupes (`proc/identity.c`),
  chaque fichier un propriétaire, un groupe et des droits. Le noyau compare les deux à
  chaque ouverture, création ou effacement (`fs/rights.c`). root passe partout. Monter
  un disque, éteindre et lire un disque brut lui sont réservés. `setuid` et « sticky »
  marchent comme sous Linux.
- **Mots de passe** : le noyau ne les connaît pas. `login`, `su` et `sudo` les vérifient avec
  `/etc/shadow`, puis changent d'utilisateur. C'est le format de Linux (`$5$`).

La suite naturelle : la protection contre
Meltdown (tables de pages séparées), absente pour l'instant.

**Réussi quand** un programme lance un autre programme et attend sa fin, et
qu'un programme fautif est arrêté sans gêner le reste (`make test-user`).

### 8. Espace utilisateur (commencé)

- La libc, avec les en-têtes standard (`stdio.h`, `stdlib.h`, `string.h`, `unistd.h`,
  `errno.h`, `time.h`, `signal.h`, `dirent.h`, `sys/*.h`, sockets, `pwd.h`...) :
  `FILE` avec tampons, `printf` complet (avec `%f`, `%e`, `%g`), `sscanf`, `strtol`,
  `qsort`, `strftime`, `getopt`, `getaddrinfo`. Une fonction qui échoue rend -1 et
  met la raison dans `errno`. Ce qui est propre à denyx est dans `<denyx/...>`.
  `make test-libc` la vérifie ; le même programme donne le même résultat sous Linux.
- `sh`, en plusieurs fichiers dans `user/bin/sh/` : tubes, redirections, variables,
  `*`, `&&`, `||`, `if`, `for`, `while`, alias, historique, Tab, Ctrl+Z, `fg` et
  `bg`. Il lit les touches une par une et tient la ligne à jour avec des séquences
  ANSI, que la console du noyau comprend.
- Une quarantaine de programmes, dont `mv`, `find`, `grep`, `sort`, `date` et
  `poweroff`. La liste est dans le README.
- `init`, le processus 1 : il lance les services de `/etc/init.conf`, les relance
  et adopte les orphelins. La commande `service` lui laisse ses demandes dans
  `/run/requests` (`make test-init`).
- Plus tard peut-être, une bibliothèque partagée (`libc.so`), une seule copie en
  mémoire pour tous les programmes. Il faut pour cela un éditeur de liens dans
  denyx, qui relie chaque programme à son lancement, des pages partagées entre
  processus et du code qui marche à n'importe quelle adresse.
- `less`, `edit` et `top` occupent tout l'écran. La console a pour eux un second écran
  et le texte en inverse, et `user/lib/libc/src/screen.c` n'envoie que les lignes qui changent.
  `top` lit `/proc/stat` et `/proc/processes` : le timer compte chaque battement au
  thread qu'il interrompt.
- Six consoles virtuelles (Alt+F1 à Alt+F6). Chacune a son contenu, ses touches en
  attente et son groupe au premier plan. Un programme hérite de la console de son
  parent, et `/dev/console` désigne toujours la sienne. Dans `init.conf`, les modes
  `console2` à `console6` y lancent un shell (`make test-consoles`).
- L'écran : 930 caractères, en normal et en gras, 16 couleurs de texte et de fond. On
  écrit en mémoire, puis seules les différences sont dessinées. Les pages de l'écran
  sont en « write-combining » : le processeur regroupe les pixels avant l'envoi.
- Les images : `img` décode le fichier avec stb_image, le réduit à la taille de l'écran
  et donne les pixels à la console par l'appel `SYS_CONSOLE_IMAGE`. Une case de la
  console contient alors un morceau d'image à la place d'un caractère : le défilement,
  le second écran et les six consoles marchent sans rien savoir de plus. Le noyau garde
  les pixels tant qu'une case les montre, et abandonne les plus anciennes images quand
  il y en a trop (`make test-img`).
- La capture d'écran : `screenshot` demande les pixels d'une console par l'appel
  `SYS_CONSOLE_CAPTURE`, et les écrit en PNG (`user/bin/screenshot/png.c`, qui contient
  une petite compression deflate). Le noyau ne relit pas l'écran : la fonction qui
  dessine les cases sait aussi dessiner dans une mémoire ordinaire, et la console
  redessine ainsi tout son contenu, curseur compris (`make test-screenshot`).
- Le premier démarrage demande un nom et un mot de passe (`user/bin/login/setup.c`). La clé
  n'en contient aucun avant.
- Les comptes : `login`, `su`, `sudo`, `passwd`, `adduser`, `id`, `chmod`, `chown` (`make
  test-login`, `make test-sudo`). Les fichiers peuvent avoir plusieurs noms (`ln`).
- À venir : les liens symboliques (`ln -s`), et `mount` depuis le shell.

**Réussi quand** on tape `ls | cat` dans le shell, sur le portable démarré avec
la clé (`make test-shell` sous QEMU).

### 9. Réseau (fait sous QEMU, à essayer sur les deux PC)

Les deux PC sont en Wi-Fi, sans câble. En attendant un pilote Wi-Fi, le réseau passe
par le téléphone, en partage de connexion USB.

- Les cartes, chacune avec son pilote :
  - `drivers/net/igb.c` : l'Intel 82576, celle de QEMU (`-device igb`). Anneaux de
    descripteurs en mémoire, interruptions MSI, lien relancé par le PHY.
  - `drivers/usb/usb_network.c` : un téléphone en partage de connexion USB. Trois
    façons d'emballer les trames : RNDIS (Android jusqu'au Pixel 5), CDC-ECM (la plus
    simple) et CDC-NCM (Pixel 6 et plus récents, plusieurs trames par transfert).
    La carte de QEMU (`-device usb-net`) propose RNDIS et ECM, dans deux
    configurations : les deux sont essayés. NCM ne l'est que sur le vrai téléphone.
    Un adaptateur USB vers Ethernet qui propose ECM ou NCM dans une de ses
    configurations marche de la même façon : `usb.c` choisit cette configuration.
- `net/` : la pile, en couches, comme dans un livre.
  - `device.c` : les cartes (`lo`, `eth0`, `usbnet0`), et le thread « net » qui traite
    chaque trame reçue. Un seul verrou (`net_lock`) protège toute la pile.
  - `ethernet.c`, `arp.c` (adresse IP vers adresse MAC), `ipv4.c` (choisir la carte
    et la passerelle), `icmp.c` (ping), `udp.c`, `tcp.c`, `dhcp.c` (demander une
    adresse au démarrage et à chaque branchement).
  - `socket.c` : les appels système, aux numéros de Linux (`socket`, `connect`,
    `bind`, `listen`, `accept`, `sendto`, `recvfrom`, `shutdown`). Une socket est un
    fichier ouvert : `read`, `write` et `close` marchent dessus.
  - Simplifications : pas de fragments IP, TCP garde seulement les segments dans
    l'ordre, pas d'IPv6.
- `/proc/network`, `/proc/arp`, `/proc/sockets` montrent l'état de la pile.
- Les programmes : `ifconfig`, `ping`, `host` (DNS), `nc`, `wget` (HTTP et HTTPS).
  Les noms se trouvent dans `/etc/hosts`, puis par DNS.
- HTTPS : TLS 1.2 avec BearSSL (brique `user/lib/ssl/`), une bibliothèque sans `malloc`
  faite pour les petits systèmes. Le hasard vient de `RDRAND` et de `/dev/random`,
  la date de `time()`, et les autorités racines de `/etc/ssl/certs`.

**Réussi quand** `ping` et `wget` marchent sur le PC de bureau à travers le
téléphone (`make test-network` et `make test-usb-network` sous QEMU).

### Plus tard

- Disques internes (NVMe, AHCI).
- Le Wi-Fi : l'Intel BE200 du PC de bureau, puis la MediaTek du portable. C'est
  beaucoup plus gros qu'une carte filaire : un microcode à charger, et le WPA2 à
  faire soi-même.
- TLS 1.3, peut-être écrit à la main pour apprendre. IPv6.

## Différences avec myos

| | myos (BIOS) | denyx (UEFI seul) |
|---|---|---|
| Texte à l'écran | VGA texte en `0xB8000` possible | pixels du framebuffer |
| Interruptions | PIC au départ, puis APIC | APIC seul, décrit par ACPI |
| Timer | PIT, puis timer de l'APIC | timer de l'APIC, HPET |
| Disque | IDE d'abord | clé USB, plus tard NVMe ou AHCI |

Un PC récent peut ne plus avoir le PIC, le PIT ni l'IDE : denyx ne compte pas
dessus.

## Organisation du code

À la racine :

- `kernel/` : le noyau, avec ses en-têtes internes.
- `user/lib/libc/` : la bibliothèque C, en `libc.a`. Chaque programme reçoit une copie des
  fonctions dont il se sert (liaison statique).
- `user/lib/ssl/` : BearSSL, telle que son auteur la distribue, en `libbearssl.a`.
- `user/lib/stb/` : stb_image, tel que son auteur le distribue. Un seul fichier, compilé
  avec le programme qui s'en sert (`img`).
- `user/` : les programmes.
- `common/` : seulement ce qui traverse une frontière entre briques.
  `bootinfo.h`, les numéros des appels système (`syscall.h`) et les codes
  d'erreur (`error_codes.h`).

Dans `kernel/`, un sous-dossier par rôle :

```
kernel/
├── makefile         compile tous les .c des sous-dossiers
├── init/            l'entrée du noyau : kmain
├── arch/x86_64/     ce qui dépend du processeur : ports, disposition en
│                      mémoire, GDT, TSS, IDT, APIC, timer, réveil des autres
│                      processeurs, changement de contexte, passage en ring 3
├── console/         texte à l'écran, police, lecture de lignes
├── drivers/         port série, horloges, PCI, claviers PS/2 et USB, clés USB,
│                      cartes réseau (net/igb.c, usb/usb_network.c)
├── lib/             kprintf, panic, memcpy...
├── acpi/            lecture des tables ACPI
├── mm/              mémoire : pages, tables de pages, kmalloc
├── sync/            verrous : spinlock (tourne en rond), mutex (endort)
├── sched/           threads, partage du temps, files d'attente
├── fs/              VFS, droits, fichiers ouverts, ext2, tmpfs, devfs, procfs
├── block/           disques et partitions
├── net/             la pile réseau : Ethernet, ARP, IPv4, ICMP, UDP, TCP, DHCP
├── proc/            processus, exec, fork, zones de mémoire, signaux, pipes,
│                      utilisateurs
└── syscall/         la table des appels système
```

Un en-tête s'inclut avec son dossier, ce qui dit d'où il vient :
`#include "lib/kprintf.h"`.

**Langue.** Les noms (fichiers, fonctions, variables) et les messages affichés
sont en anglais. Les commentaires et la documentation sont en français.
