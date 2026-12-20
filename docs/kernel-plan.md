# Plan du noyau d'os-fi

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
│  pipes                   │  ramdisk · devfs · procfs     │
├──────────────────────────┼───────────────────────────────┤
│ 4. ORDONNANCEUR          │ PILOTES                       │
│  threads, context_switch │  console · timer · clavier    │
│  round-robin, verrous    │  (plus tard : USB, disques,   │
│  files d'attente (sleep) │   réseau)                     │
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

Après `ExitBootServices`, le firmware ne lit plus la clé pour nous. Pour y
accéder lui-même, le noyau aurait besoin d'un pilote xHCI (le contrôleur
USB 3), de la pile USB et du protocole USB Mass Storage : l'un des pilotes les
plus difficiles d'un OS.

On utilise donc un **ramdisk** : le système de fichiers est copié en mémoire
au démarrage.

```
   clé USB (partition EFI, FAT32)             mémoire
 ┌──────────────────────────────┐        ┌──────────────────┐
 │ \EFI\BOOT\BOOTX64.EFI        │───────▶│ chargeur         │
 │ \OSFI\KERNEL.ELF             │───────▶│ noyau            │
 │ \OSFI\ROOT.IMG               │───────▶│ ramdisk = « / »  │
 └──────────────────────────────┘        └──────────────────┘
       lus par le chargeur, grâce aux services du firmware
```

1. `ROOT.IMG` contient tous les fichiers du système (`/bin/sh`, `/bin/ls`...).
2. Le chargeur le lit comme il lit déjà `KERNEL.ELF`, et passe son adresse et
   sa taille dans `boot_info`.
3. Le noyau monte ce contenu comme racine `/`, sans aucun pilote de disque.

Conséquence : les modifications sont perdues à l'extinction, comme avec un
Linux live. Écrire sur la clé demandera un pilote de stockage USB, prévu plus tard.

**Format de `ROOT.IMG`.** Proposition : commencer par une archive **tar**. La
commande `tar` la fabrique sans être root, et la lire demande peu de code. Elle
est en lecture seule ; un petit système de fichiers en mémoire (tmpfs) servira
pour écrire, par exemple dans `/tmp`. ext2 pourra la remplacer ensuite.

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
| `0x0000000000000000` | les programmes (vide pour l'instant) |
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
- Lecture de lignes (`read_line`), et une petite invite dans le noyau pour
  l'essayer. Le programme `sh` la remplacera à l'étape 8.

Le clavier intégré du portable est en PS/2, celui du PC de bureau est en USB.

### Pilote : USB et clavier USB (fait sous QEMU, à confirmer sur le PC de bureau)

- Bus PCI : trouver les contrôleurs, et recevoir leurs interruptions (MSI).
- xHCI, le contrôleur USB 3 : `drivers/usb/xhci.c`.
- Reconnaître les périphériques, derrière des hubs aussi, et les suivre quand on
  les branche ou débranche : `drivers/usb/usb.c`. La commande `usb` les affiche.
- Clavier HID, en mode simple (« boot protocol ») : il donne les mêmes codes que
  le PS/2, donc la disposition et la lecture de lignes servent aux deux.

Pas géré : les contrôleurs plus anciens (EHCI et avant), et tout ce qui n'est
pas un clavier. La souris, la clé et les autres sont reconnues, sans plus.

**Réussi quand** les touches tapées s'affichent à l'écran (`make
test-keyboard`).

### 5. Fichiers

- Chargeur : lire `\OSFI\ROOT.IMG` et l'ajouter à `boot_info`.
- VFS : une interface commune à tous les systèmes de fichiers.
- Ramdisk en lecture, puis tmpfs, devfs (`/dev/console`) et procfs.
- Descripteurs de fichiers.

**Réussi quand** le noyau liste `/` et affiche un fichier de `ROOT.IMG`.

### 6 et 7. Processus et appels système

Ces deux briques se construisent ensemble, car un programme en ring 3 ne peut
rien montrer sans appel système. Dans l'ordre :

1. `syscall`/`sysret`, et un programme en ring 3 qui appelle `write` et `exit` ;
2. `exec` : charger un ELF depuis `/bin` ;
3. `fork` et `wait`, puis `open`, `read`, `close`, `brk` ;
4. les pipes, puis les signaux.

Le noyau doit vérifier chaque adresse reçue d'un programme avant de l'utiliser.

**Réussi quand** un programme lance un autre programme et attend sa fin, et
qu'un programme fautif est arrêté sans gêner le reste.

### 8. Espace utilisateur

- Petite libc : `printf`, `malloc`, fonctions de chaînes.
- `sh`, puis `ls`, `cat`, `echo`...

**Réussi quand** on tape `ls | cat` dans le shell, sur le portable démarré avec
la clé.

### Plus tard

- USB Mass Storage, sur le pilote xHCI déjà écrit (écrire sur la clé).
- Disques internes (NVMe, AHCI), réseau.

## Différences avec myos

| | myos (BIOS) | os-fi (UEFI seul) |
|---|---|---|
| Texte à l'écran | VGA texte en `0xB8000` possible | pixels du framebuffer |
| Interruptions | PIC au départ, puis APIC | APIC seul, décrit par ACPI |
| Timer | PIT, puis timer de l'APIC | timer de l'APIC, HPET |
| Disque | IDE d'abord | ramdisk, puis USB, NVMe ou AHCI |

Un PC récent peut ne plus avoir le PIC, le PIT ni l'IDE : os-fi ne compte pas
dessus.

## Organisation du code

À la racine :

- `kernel/` : le noyau, avec ses en-têtes internes.
- `user/` : la libc et les programmes ; nouvelle brique, créée à l'étape 6.
- `common/` : seulement ce qui traverse une frontière entre briques.
  `bootinfo.h` aujourd'hui, puis les numéros d'appels système et les codes
  d'erreur.

Dans `kernel/`, un sous-dossier par rôle. ✓ = existe déjà, les autres seront
créés à l'étape indiquée, quand ils auront du contenu.

```
kernel/
├── makefile         ✓ compile tous les .c des sous-dossiers
├── init/            ✓ l'entrée du noyau : kmain
├── arch/x86_64/     ✓ ce qui dépend du processeur : ports, disposition en
│                      mémoire, GDT, TSS, IDT, APIC, timer, réveil des autres
│                      processeurs, changement de contexte ; étape 6 : syscall
├── console/         ✓ texte à l'écran, police, lecture de lignes
├── drivers/         ✓ port série, horloges, claviers PS/2 et USB, PCI
├── lib/             ✓ kprintf, panic, memcpy...
├── acpi/            ✓ lecture des tables ACPI
├── mm/              ✓ mémoire : pages, tables de pages, kmalloc
├── sync/            ✓ verrous : spinlock (tourne en rond), mutex (endort)
├── sched/           ✓ threads, partage du temps, files d'attente
├── fs/                étape 5 : VFS, ramdisk, tmpfs, devfs, procfs
├── proc/              étape 6 : processus, exec, fork, signaux, pipes
└── syscall/           étape 7 : la table des appels système
```

Un en-tête s'inclut avec son dossier, ce qui dit d'où il vient :
`#include "lib/kprintf.h"`.

**Langue.** Les noms (fichiers, fonctions, variables) et les messages affichés
sont en anglais. Les commentaires et la documentation sont en français.
