# denyx

Un système d'exploitation écrit de zéro, qui démarre uniquement en UEFI.

## Étape 1 : le chargeur UEFI

Le firmware lance `\EFI\BOOT\BOOTX64.EFI` (brique `boot`), qui :

1. récupère l'écran (GOP), les tables ACPI et la carte mémoire ;
2. crée les tables de pages : toute la RAM à l'identique, le noyau à
   `0xFFFFFFFF80000000` avec des droits par segment ;
3. lit `\DENYX\KERNEL.ELF`, le vérifie et le place en mémoire ;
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
| `user/lib/libc/` | brique : la bibliothèque C, compilée en `build/user/lib/libc/lib/libc.a` |
| `user/lib/ssl/` | brique : BearSSL, le chiffrement de https, compilé en `build/user/lib/ssl/libbearssl.a` |
| `user/lib/stb/` | stb_image, qui lit les images PNG, JPEG, BMP et GIF : un seul fichier, compilé avec `img` |
| `user/` | brique : les programmes de `/bin`, liés à `libc.a` |
| `user/tcc/` | brique : le compilateur C TinyCC, et ce qu'il lui faut dans `/usr` |
| `sdk/` | brique : `denyx-cc`, pour compiler sur le PC avec clang des programmes pour denyx |
| `rootfs/` | brique : la racine du système (`/etc`, `/home`...), complétée par `/bin` et `/usr` |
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
| `make run DIRTY=1`, `make test-shell DIRTY=1` | la mémoire de la machine part d'octets au hasard, comme sur un vrai PC ; QEMU la donne sinon pleine de zéros, ce qui cache les valeurs que le noyau oublie de préparer |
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
| `make test-img` | affiche un JPEG et un PNG avec `img`, puis retrouve les pixels dans l'écran de QEMU |
| `make test-screenshot` | fait une capture avec `screenshot`, et la compare au pixel près à l'écran de QEMU |
| `make test-consoles` | deux programmes à la fois, chacun sur sa console, avec Alt+F2 |
| `make test-jobs` | suspend un programme avec Ctrl+Z, puis le reprend |
| `make test-sudo` | lance une commande au nom de root avec `sudo`, mot de passe tapé au clavier |
| `make test-login` | crée un compte comme au premier démarrage (avec son `.shrc`), sort et rentre |
| `make test-init` | init lance, relance et arrête des services |
| `make test-user` | un programme fait tout ce qui est interdit : le noyau doit tenir |
| `make test-libc` | la libc : printf, strtol, qsort, sscanf, FILE, les dates... |
| `make test-tcc` | compile dans denyx un programme, `libctest`, des programmes de `/bin`, le shell, puis tcc lui-même |
| `make test-network` | DHCP, ping, UDP et TCP, en local et vers un petit serveur sur le PC |
| `make test-ssh` | `poll`, puis `ssh` contre un serveur de test sur le PC : commandes, gros transferts, clés d'hôte de quatre sortes, serveurs fautifs refusés |
| `make test-ssh-keys` | une session `ssh` tapée au clavier, avec un écran plein comme celui de vim, comparé au pixel près |
| `make test-usb-network` | une carte réseau USB en ECM, comme un adaptateur vers Ethernet : ping, puis débranchée |
| `make test-usb-network-rndis` | la même en RNDIS, comme un téléphone en partage de connexion |
| `make test-usb-network-hub` | la même derrière un hub |
| `make test-usb-disk` | lit toute une clé USB et vérifie les données |
| `make test-usb-late` | la clé apparaît tard : le noyau doit l'attendre |
| `make test-ext2` | écrit des fichiers sur la partition système, puis Linux la vérifie |
| `make test-no-root` | sans partition système, la console de secours doit répondre |
| `make sdk` | prépare `build/sdk/` : `denyx-cc`, les en-têtes et la libc, pour compiler sur le PC |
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
| `sudo commande` | lance une commande au nom de root, avec son propre mot de passe (groupe `admin`) |
| `sudo -u anne commande` | la même chose au nom d'anne |
| `passwd` | change son mot de passe ; root peut changer celui des autres |
| `adduser anne`, `adduser -d anne` | crée un compte, le retire (ses fichiers restent) |
| `id`, `whoami` | qui on est, et ses groupes |
| `chmod 640 f`, `chmod u+x f` | change les droits d'un fichier (`-R` : tout un dossier) |
| `chown anne:anne f` | donne un fichier ; réservé à root |
| `ln ancien nouveau` | un second nom pour le même fichier |
| `umask 027` | les droits retirés aux fichiers qu'on va créer |

`ls` écrit les dossiers en bleu et les programmes en vert : ce sont les fichiers qui
ont un `x` dans leurs droits. `ls -l` montre les droits, le propriétaire et le groupe. Dans `rwxr-x---`, les trois
premières lettres valent pour le propriétaire, les trois suivantes pour le groupe, et
les dernières pour tous les autres. Un script se lance par son nom après
`chmod +x script`.

Les comptes sont dans `/etc/passwd` et `/etc/group`. Les mots de passe sont dans
`/etc/shadow`, que seul root peut lire. Ils n'y sont pas écrits en clair : on garde
le résultat d'un calcul (SHA-256, 5000 tours) qu'on ne sait pas remonter. `passwd`,
`su` et `sudo` sont « setuid » (le `s` de `ls -l /bin/su`) : ils agissent au nom de root,
quel que soit celui qui les lance, et vérifient eux-mêmes ce qu'il peut faire.

Les membres du groupe `admin`, comme ce premier utilisateur, peuvent aussi éteindre le PC et agir sur
les services. Eux seuls ont droit à `sudo`, qui demande leur propre mot de passe : `su` demande
celui de root, à n'importe qui. Pour donner ce droit à anne, ajouter son nom au bout de la
ligne `admin` de `/etc/group` (`sudo edit /etc/group`), séparé du précédent par une virgule ;
l'enlever le lui reprend. La commande lancée par `sudo` ne reçoit pas les variables de celui qui
demande, mais des neuves : `PATH=/bin`, `HOME`, `USER` et `SHELL` de root, et `SUDO_USER`, qui dit
qui a demandé. Sans « / », elle est cherchée dans `/bin` seulement. `cd` et les autres commandes
du shell lui-même ne passent pas par `sudo` : pour un shell de root, taper `sudo sh` ou `su`.

Dans le projet, `rootfs/rights.conf` dit à qui est chaque fichier du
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
`"$@"`. `source fichier` l'exécute dans le shell actuel.
L'historique est dans `~/.sh_history`. Il manque `$(commande)`, les calculs `$((1+2))` et les fonctions.

Au démarrage, le shell lit `.shrc` dans le dossier de l'utilisateur (`~`), s'il existe :
c'est la place des alias, comme `.bashrc` pour bash sous Linux. Chaque nouveau compte
en reçoit un, copié de `/etc/skel/.shrc` (`rootfs/etc/skel/` dans le projet), avec
l'alias `ll` pour `ls -la`. Tout fichier posé dans `/etc/skel` est donné de la même
façon aux comptes créés ensuite. Pour ajouter un alias : `edit ~/.shrc`, puis
`source ~/.shrc` pour l'avoir tout de suite. Un compte créé avant n'a pas ce fichier :
`cp /etc/skel/.shrc ~` le lui donne.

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
caractère absent. Les séquences ANSI comprises sont dans `kernel/console/console.h` :
celles dont se servent les programmes de denyx, et celles qu'envoient à un terminal
« xterm » les programmes d'une autre machine, vus à travers `ssh`.

`img photo.png` affiche une image dans le terminal, en vrais pixels, dans un cadre qui
porte son nom : PNG, JPEG, BMP ou GIF. Une image plus grande que l'écran est réduite, et
le cadre le dit (« 68% »). Elle occupe ensuite des cases de la console, comme du texte :
elle défile avec lui, elle est toujours là au retour de `less` ou d'une autre console, et
`clear` l'efface. Deux images sont fournies pour essayer :

```
img /usr/share/pictures/julia.jpg
img /usr/share/pictures/colors.png
```

Pour une image à soi, `wget` va la chercher. Le décodage est celui de
[stb_image](https://github.com/nothings/stb), dans le domaine public (`user/lib/stb/`,
voir son `LISEZMOI.md`). Un programme dessine une image avec `console_image`, de
`<denyx/system.h>` : `user/bin/img.c` montre comment.

`screenshot` enregistre ce que montre l'écran dans une image PNG, texte et images
compris :

```
screenshot                  # dans screenshot-20261223-103605.png (la date et l'heure)
screenshot essai.png        # dans ce fichier
screenshot -d 5 -q &        # dans 5 secondes : le temps de lancer top ou edit
sudo screenshot -c 2        # la console 2, depuis une autre
```

L'image est celle de la console où la commande est lancée, même si une autre est
affichée à ce moment-là. Voir celle d'un autre utilisateur est réservé à root. Le noyau
ne relit pas l'écran, ce qui serait lent : il redessine en mémoire ce que la console
contient, et le résultat est le même au pixel près. Un écran de texte de 1920×1080
donne un fichier d'environ 60 Ko.

Pour sortir l'image de denyx, le plus simple est le réseau. Sur un autre PC, `nc -l 9000
> essai.png` attend l'image ; dans denyx, `screenshot - | nc 192.168.1.20 9000`
l'envoie (l'adresse est celle de ce PC). Sinon, le fichier est sur la clé : Linux sait
lire sa seconde partition.

### Les programmes

Chacun affiche son mode d'emploi quand on se trompe, par exemple avec `tr` seul.

| | |
|---|---|
| Fichiers | `ls` (`-l` : détails, `-a` : cachés), `stat`, `file` (ce qu'est un fichier, d'après son contenu), `cp`, `mv`, `rm` (`-r`), `mkdir`, `rmdir`, `touch`, `find . -name '*.c'`, `du` (`-h`), `df` |
| Texte | `cat`, `head` et `tail` (`-n 5`, `tail -f` attend la suite), `grep` (`-i -v -n -c -r`), `sort` (`-n -r -u -k 2`), `uniq` (`-c`), `cut -d : -f 1`, `tr a-z A-Z`, `tee`, `wc`, `hexdump` |
| Système | `date`, `uptime`, `free`, `uname`, `lspci` (les périphériques du PC, dont la carte réseau), `lsusb` (ce qui est branché en USB), `env`, `ps`, `kill`, `timeout 5 commande`, `sleep`, `sync`, `clear`, `reboot`, `poweroff` |

| Images | `img photo.png` (PNG, JPEG, BMP, GIF), `screenshot` (une capture de l'écran, en PNG), voir « L'écran et les consoles » |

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

Avec un câble, un adaptateur USB vers Ethernet (prise RJ45) apparaît lui aussi comme
`usbnet0`, s'il propose le mode standard ECM ou NCM : c'est le cas des puces Realtek
RTL8152, RTL8153 et RTL8156 et des ASIX récentes. `lsusb` le montre alors avec `ecm`
ou `ncm` ; s'il dit `not used`, la puce demande un pilote que denyx n'a pas. Il peut
être derrière un hub, USB 3 compris.

| | |
|---|---|
| `ifconfig` | les cartes, leur adresse et ce qu'elles ont reçu. `ifconfig eth0 dhcp` redemande une adresse, `ifconfig eth0 10.0.2.20/24 gw 10.0.2.2 dns 10.0.2.3` en fixe une (root) |
| `ping 10.0.2.2` | `-c 3` : trois fois seulement. Ctrl+C arrête et fait le compte |
| `host example.com` | l'adresse d'un nom (`/etc/hosts`, puis DNS) |
| `wget https://example.com/` | télécharge en HTTP ou en HTTPS (`-O -` : à l'écran, `-O fichier`). Suit les pages déplacées |
| `nc 10.0.2.2 8000`, `nc -l 5000` | envoie le clavier à un serveur et montre sa réponse, ou attend une connexion. `-u` : en UDP |
| `ssh denis@192.168.1.20` | ouvre un shell sur une autre machine, par une connexion chiffrée. Voir « ssh » plus bas |

Pour essayer `wget` sous QEMU, lancer sur le PC `python3 -m http.server 8000` dans un
dossier, puis dans denyx `wget -O - http://10.0.2.2:8000/`.

HTTPS passe par TLS 1.2, avec la bibliothèque BearSSL (brique `user/lib/ssl/`, voir
`user/bin/wget/tls.c`). Le certificat du serveur doit être signé par l'une des
autorités de `/etc/ssl/certs/ca-certificates.crt`, copié d'Ubuntu
(`rootfs/etc/ssl/certs/`). Il est aussi vérifié pour le nom demandé et pour la date
du jour : une horloge fausse fait refuser les certificats.

`ping` vers Internet ne marche pas sous QEMU sur un PC Ubuntu ordinaire : QEMU n'a pas
le droit d'y envoyer de ping (`sysctl net.ipv4.ping_group_range`). `ping 10.0.2.2`,
`host` et `wget` marchent.

`/proc/network`, `/proc/arp` et `/proc/sockets` montrent l'état du réseau.

### ssh

`ssh` ouvre un shell sur une autre machine, ou y lance une commande. Tout ce qui passe
est chiffré, mot de passe compris.

```
ssh denis@192.168.1.20              # un shell ; exit ou Ctrl+D pour revenir
ssh denis@192.168.1.20 ls -l /tmp   # une seule commande ; son code de retour est rendu
ssh -p 2222 denis@serveur           # un autre port que 22
ssh -t denis@serveur top            # -t : un terminal aussi pour une commande
cat liste | ssh denis@serveur sort > triee      # dans des tubes, comme tout programme
ssh -v denis@serveur                # -v : dit ce qui se passe, pour comprendre un refus
```

Sans nom avant le `@`, c'est celui du compte de denyx. La première fois, `ssh` montre
l'empreinte de la clé de la machine et demande s'il faut continuer : c'est le moment de
la comparer à celle que la machine annonce (`ssh-keygen -lf
/etc/ssh/ssh_host_ed25519_key.pub`, tapé sur elle). Une fois acceptée, la clé est
retenue dans `~/.ssh/known_hosts`, au même format qu'OpenSSH. Si elle change un jour,
`ssh` refuse de se connecter et dit quelle ligne retirer : c'est soit une machine
réinstallée, soit quelqu'un qui se fait passer pour elle.

Dans une session, tout ce qu'on tape part à l'autre machine, Ctrl+C et Ctrl+Z compris.
Pour couper une session qui ne répond plus : Entrée, puis `~` et `.`. Les programmes
en plein écran de l'autre machine s'affichent comme dans un terminal « xterm » : vim,
less, top, htop, nano, man et ollama ont été essayés. Le clavier de denyx n'a pas encore les
touches F1 à F12 ni Inser, que certains demandent (htop se quitte avec `q`).

Ce que `ssh` sait faire, et ce qui lui manque :

| | |
|---|---|
| Entrer | par mot de passe, ou par les questions que pose le serveur. **Pas encore par clé** (`~/.ssh/id_ed25519`) : un serveur qui n'accepte que les clés est refusé, avec un message qui le dit |
| Clé de la machine | Ed25519, ECDSA (P-256, P-384, P-521), RSA de 1024 à 4096 bits avec SHA-2. `ssh-rsa` avec SHA-1 est refusé |
| Échange de clés | `curve25519-sha256`, `ecdh-sha2-nistp256`, avec la protection contre l'attaque Terrapin |
| Chiffrement | `chacha20-poly1305@openssh.com`, `aes256-ctr`, `aes192-ctr`, `aes128-ctr` avec `hmac-sha2-256` ou `hmac-sha2-512` |
| Pas fait | `scp` et `sftp`, les tunnels (`-L`, `-R`), `~/.ssh/config`, IPv6 |

C'est un client écrit pour denyx (`user/bin/ssh/`, un fichier par couche du protocole,
chacun avec son explication), et non OpenSSH ou Dropbear : ceux-ci attendent d'un
système bien plus que denyx n'offre. Les calculs de chiffrement sont ceux de BearSSL,
déjà là pour https. Deux manquaient et sont écrits ici, vérification de signature
Ed25519 et sceau Poly1305 : ils donnent les réponses des exemples de leurs RFC, et les
mêmes que la bibliothèque « cryptography » de Python sur 3000 cas tirés au hasard.

Pour surveiller à la fois le clavier et le réseau, `ssh` a demandé un nouvel appel
système, `poll` (`poll.h`), que tout programme peut utiliser.

Les clés d'une connexion sont tirées de `/dev/random`. Le noyau y mêle le générateur du
processeur (RDRAND) quand il existe, l'heure, et l'instant exact de chaque interruption :
touche, paquet du réseau, battement d'horloge. `ssh -v` dit sur sa première ligne si le
processeur a fourni sa part.

`make test-ssh` éprouve `ssh` contre `qemu/ssh_server.py`, un serveur SSH écrit pour
les tests avec une autre bibliothèque de chiffrement que denyx : si les deux se
comprennent, c'est que chacun suit le protocole. Ce serveur ne lance aucun programme
(il a ses propres commandes : `echo`, `cat`, `sum`...), ne répond qu'à QEMU, et son
compte `test` / `not-a-secret` n'existe que chez lui. Ses clés d'hôte sont fabriquées
dans `build/` au premier essai : le projet ne contient aucune clé privée.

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
besoin que du contenu de `build/user/lib/libc/` : `include/` (les en-têtes), `lib/libc.a`
(le code) et `lib/crt0.o` (le départ du programme). `nm build/user/lib/libc/lib/libc.a` en
montre les fonctions.

Elle suit les en-têtes standard, comme sous Linux : `stdio.h` (`FILE`, `printf`
avec `%f`, `fopen`, `getline`, `sscanf`), `stdlib.h` (`malloc`, `strtol`, `qsort`,
`exit`...), `string.h`, `unistd.h`, `fcntl.h`, `errno.h`, `time.h` (`strftime`,
`localtime`), `signal.h`, `dirent.h`, `sys/stat.h`, `sys/wait.h`, `sys/mman.h`,
les sockets (`sys/socket.h`, `netinet/in.h`, `arpa/inet.h`, `netdb.h`), `pwd.h`, `setjmp.h`,
`grp.h`... Une fonction qui échoue rend -1 et met la raison dans `errno`, que
`strerror` ou `perror` mettent en mots. Ce qui est propre à denyx est dans
`<denyx/...>` : `system.h` (clavier, consoles, `sleep_ms`), `text.h`, `screen.h`,
`users.h` et `network.h`.

`math.h` (`sin`, `sqrt`, `pow`, `exp`, `log`... en `float`, `double` et `long double`)
et `fenv.h` viennent de [musl](https://musl.libc.org) 1.2.5, sous licence MIT, dans
`user/lib/libc/musl/` (voir son `LISEZMOI.md`). Ils sont dans `libc.a` : `-lm` est
accepté, mais n'ajoute rien. Comme chez musl, ces fonctions ne changent pas `errno` :
une erreur se lit avec `fetestexcept`. La libc a aussi `locale.h` (seulement la locale
« C »), `popen`, `tmpfile`, `mkstemp`, `fscanf`, `%a` dans `printf` et les nombres en
base 16 dans `strtod` (« 0x1p4 »). Les nombres à virgule de `printf` (`%e`, `%f`, `%g`)
sont écrits par le code de musl, exact jusqu'au dernier chiffre.

### Compiler dans denyx

denyx a son compilateur C : [TinyCC](https://bellard.org/tcc/), ou `tcc`. C'est un seul
petit programme qui lit le C, écrit le code machine et assemble le programme final
avec la libc.

```
edit hello.c
tcc hello.c -o hello
./hello
```

Un exemple est prêt dans `/usr/src/examples/hello.c`. En plusieurs fichiers :
`tcc -c a.c` fabrique `a.o`, puis `tcc a.o b.o -o programme` les assemble. Les options
sont celles de gcc : `-I`, `-D`, `-c`, `-o`, `-E`, `-Wall`, `-g`... (`tcc -h`).

| Dans denyx | |
|---|---|
| `/bin/tcc` | le compilateur |
| `/usr/include/` | les en-têtes de la libc |
| `/usr/lib/libc.a`, `crt1.o`, `crti.o`, `crtn.o` | la libc, et le départ de chaque programme |
| `/usr/lib/tcc/` | ce qui est propre à tcc : `include/` (`stdarg.h`, `stddef.h`...) et `libtcc1.a` |
| `/usr/src/bin/` | les sources des programmes de `/bin` : `tcc /usr/src/bin/wc.c -o wc` |
| `/usr/src/tcc/` | les sources de tcc : `cd /usr/src/tcc`, puis `sh build.sh /tmp/tcc2` le recompile avec lui-même |

tcc compile très vite, mais n'optimise presque pas : ses programmes sont plus gros
et plus lents que ceux de gcc. Ceux de `/bin` restent compilés par gcc, sous Linux.

Ce qui ne marche pas encore : `tcc -run` (lancer sans écrire le programme),
`-ftest-coverage`, `-bt` et `-b`. Il n'y a pas non plus de `make` dans denyx, ni les
fonctions de `math.h` au-delà de `ldexp`, `frexp` et `fabs` (`sin`, `sqrt`...).

La brique `user/tcc/` contient TinyCC tel que ses auteurs le distribuent, dans
`tinycc/`, avec sa licence (LGPL 2.1, `tinycc/COPYING`). Rien n'y est modifié : les
réglages pour denyx sont dans `config.h` et `denyx.c`, et le `makefile` explique le
reste. Elle fabrique aussi `build/user/tcc/host/tcc`, un tcc qui tourne sous Linux et
compile pour denyx : pratique pour essayer sans démarrer la machine virtuelle.

### Compiler sur le PC, hors du projet

`make sdk` (ou `make` tout court) prépare `build/sdk/` : de quoi compiler un programme
pour denyx depuis n'importe quel dossier du PC, avec clang, sans le ranger dans
`user/bin/`. C'est un compilateur « croisé » : il tourne sous Linux et fabrique des
programmes pour denyx.

| Dans `build/sdk/` | |
|---|---|
| `bin/denyx-cc` | le compilateur : un script qui appelle `clang-18` avec les options qu'il faut pour denyx |
| `bin/denyx-ar` | fabrique une bibliothèque `.a` |
| `sysroot/usr/include/` | les en-têtes de la libc, et ceux de BearSSL |
| `sysroot/usr/lib/` | `libc.a`, `crt0.o` (le départ de chaque programme) et `libbearssl.a` |
| `example/` | un petit projet avec son makefile, à recopier pour commencer le sien |

Pour avoir les deux commandes partout, ajouter cette ligne à la fin de `~/.bashrc`, puis
ouvrir un nouveau terminal :

```
export PATH="$HOME/dev_perso/os-fi/build/sdk/bin:$PATH"
```

Ensuite, dans n'importe quel dossier :

```
denyx-cc hello.c -o hello
denyx-cc -O2 -Wall -c a.c          fabrique a.o seulement
denyx-cc a.o b.o -o programme      assemble des fichiers .o
```

Les options sont celles de clang (`-O2`, `-g`, `-Wall`, `-I`, `-D`, `-std=c11`...).
`denyx-cc` y ajoute les réglages de `user/makefile` : les en-têtes et la libc de denyx
à la place de ceux d'Ubuntu, un programme statique, et `crt0.o` au début. Il définit
`__denyx__` et retire `__linux__`, pour qu'un logiciel puisse reconnaître denyx avec
`#ifdef __denyx__`. Le script `sdk/denyx-cc` explique chaque option.

Pour un projet en plusieurs fichiers, recopier `build/sdk/example/` : son makefile
fabrique une bibliothèque avec `denyx-ar`, puis un programme qui s'en sert. Pour
compiler pour denyx un logiciel écrit pour Linux, il suffit souvent de lancer son
makefile avec `make CC=denyx-cc AR=denyx-ar`. S'il lui manque une fonction de la libc,
l'éditeur de liens la nomme : « undefined reference to ... ».

`build/sdk/` ne dépend pas de l'endroit où il se trouve : on peut le copier ailleurs.
`make clean` l'efface avec le reste, et `make` le refait, toujours avec la libc du
moment.

### Les deux partitions

| Partition | Format | Contenu | Construite depuis |
|---|---|---|---|
| 1, `DENYX-BOOT` | FAT32 | le chargeur et le noyau, pour démarrer | `build/esp/` |
| 2, `DENYX-ROOT` | ext2 | le système : `/bin`, `/etc`, `/home` | `build/rootfs/` |

Dans le projet, `rootfs/` est la racine du système : `rootfs/etc/motd` devient
`/etc/motd`. Pour ajouter un fichier ou un dossier, le poser là et relancer
`make`. `build/rootfs/` montre le résultat complet, avec les programmes dans
`/bin`.

`rootfs/home/` est à part : c'est ce que reçoit le compte créé au premier démarrage.
denyx déplace alors tout son contenu dans le dossier de ce compte (`/home/denis`) et
le lui donne. Un programme compilé sur ce PC avec `denyx-cc` et posé là y arrive prêt
à être lancé : l'image garde son droit d'exécution (`644/755` dans
`rootfs/rights.conf`). Les comptes créés ensuite avec `adduser` n'ont que les
fichiers de `/etc/skel`. Avec `make run LOGIN=root`, personne n'est créé : ces
fichiers restent dans `/home`, à root.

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
`addr2line -e build/esp/DENYX/KERNEL.ELF ffffffff80001908`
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

- le contenu de `build/esp/` sur `DENYX-BOOT` ;
- `build/rootfs/bin/` sur `DENYX-ROOT`, et dans `etc/` les fichiers modifiés, sauf `passwd`,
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
