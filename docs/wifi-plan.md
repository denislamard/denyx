# Plan du Wi-Fi de denyx

Le but : que denyx se connecte à la box par la carte Wi-Fi du PC de bureau, une
Intel BE200 (Wi-Fi 7, `8086:272b`, à l'adresse PCI `86:00.0`), et par celle du
portable, une MediaTek MT7902 (Wi-Fi 6, `14c3:7902`, à l'adresse PCI `02:00.0`).

Les deux cartes n'ont rien en commun pour démarrer : chacune a son pilote et sa
partie de ce document. À partir de la recherche des réseaux, tout ce qui ne dépend
pas de la carte (WPA2, `wlan0`, la commande `wifi`) servira aux deux.

## Pourquoi c'est plus gros qu'une carte filaire

Une carte filaire comme l'Intel 82576 (`drivers/net/igb.c`) sait tout faire dès la
mise sous tension : on lui donne des anneaux de tampons et elle envoie des trames.

Une carte Wi-Fi est un petit ordinateur. Elle a ses propres processeurs, et le
programme qu'ils exécutent, le *firmware* (ou microcode), n'est pas dans la carte :
c'est au système de le lui donner à chaque démarrage. Sans firmware, la carte ne
sait ni chercher les réseaux, ni émettre. Ensuite, on ne lui parle plus par des
registres mais par des *commandes* (« cherche les réseaux », « associe-toi à
celui-ci »), et elle répond par des *messages*.

Enfin, le chiffrement WPA2 n'est pas fait par la carte : l'échange des clés avec
la box (les quatre messages EAPOL) est le travail du système.

## Les étapes

| | Étape | État |
|---|---|---|
| 1 | Trouver la carte et démarrer son firmware | Intel : écrit, à essayer sur le PC de bureau. MediaTek : **marche** sur le portable (22 décembre 2026) |
| 2 | Chercher les réseaux (scan) et les afficher | La liste commune est écrite et testée. MediaTek : **marche** sur le portable (23 décembre 2026, 8 réseaux trouvés). Intel : à faire |
| 3 | Se connecter à la box, en deux parties (voir plus bas) | **marche** sur le portable en 2,4 GHz, clés WPA2 comprises (23 décembre 2026). En 5 GHz sur le canal 52, la box ne répond pas : à comprendre |
| 4 | La carte devient `wlan0` dans la pile réseau, DHCP | **marche** sur le portable en 2,4 GHz (23 décembre 2026) : un `wget` en https est passé par le Wi-Fi, sans câble |
| 5 | Connexion automatique au démarrage si `/etc/wifi.conf` existe | **marche** sur le portable d'après Denis (23 décembre 2026) : connecté après un redémarrage (`wifi auto`, lancé par `/etc/init.conf`) |

## Étape 1 sur l'Intel BE200 : trouver la carte et démarrer son firmware

### Les fichiers

- `kernel/drivers/wifi/iwlwifi_hardware.h` : les registres de la carte et les
  structures qu'elle lit en mémoire.
- `kernel/drivers/wifi/iwlwifi_firmware.c` : lit le fichier firmware et le découpe.
- `kernel/drivers/wifi/iwlwifi.c` : le pilote. Son en-tête raconte tout le
  démarrage, pas à pas.
- `kernel/drivers/pci.c` : deux ajouts, `pci_set_interrupt_msix` (la carte ne
  connaît que les interruptions MSI-X) et `pci_config_read`.

### Le fichier firmware

C'est `iwlwifi-gl-c0-fm-c0-c101.ucode`, 2,2 Mo : « gl » est la puce (Gale Peak),
« fm » sa radio, « c101 » la version. C'est le même fichier que Linux charge sur ce
PC. Il est fait d'une suite de blocs « type, longueur, valeur ». Ceux qui comptent :

- les *sections* : les morceaux de programme, en trois groupes. LMAC est le
  processeur qui tient la radio, UMAC celui qui tient le protocole, et PAGING est du
  code que la carte va chercher quand elle en a besoin ;
- l'*image loader* (IML) : un petit programme que la ROM de la carte exécute en
  premier, et qui charge le reste.

### Comment la carte charge son firmware

Sur cette génération, le pilote ne pousse pas le firmware dans la carte. Il fait
l'inverse : il pose les sections en mémoire, écrit une « fiche » (`context_info`)
qui dit où elles sont et où sont les anneaux de réception, donne l'adresse de la
fiche à la carte, puis dit à la ROM de démarrer. La carte vient alors lire elle-même
la mémoire du PC. Quand son firmware tourne, elle envoie son premier message :
ALIVE, avec l'état `0xCAFE`.

### Le firmware n'est pas dans le dépôt

Intel permet de redistribuer ce fichier tel quel, avec sa licence, mais pas de le
modifier ni de le désassembler. Pour garder le dépôt simple et public, le fichier
n'y est pas : `rootfs/makefile` le copie depuis `/lib/firmware` de ce PC au moment
de fabriquer l'image, et y joint la licence (`rootfs/lib/firmware/LICENCE.iwlwifi_firmware`).
Sur un PC sans ce fichier, l'image se fabrique quand même, sans Wi-Fi.

Le pilote, lui, reprend les registres et les structures du pilote `iwlwifi` de
Linux, qu'Intel publie sous deux licences au choix (GPL-2.0 ou BSD-3-Clause). denyx
prend la BSD : la mention d'Intel est en tête de `iwlwifi_hardware.h`.

### Ce qui est vérifié, et ce qui ne l'est pas

QEMU n'imite pas cette carte. Sous QEMU, on vérifie seulement que le noyau lit et
découpe bien le fichier firmware :

    make test-wifi-firmware

Le noyau additionne tous les octets des sections, et `qemu/wifi_firmware_sum.py`
refait le calcul de son côté : les deux sommes doivent être égales.

Le démarrage de la carte ne s'essaie que sur le PC de bureau, démarré avec la clé.

### L'essai sur le PC

    make usb DEV=/dev/sdX

Puis démarrer le PC de bureau sur la clé. Dans la partie « Network » de l'écran de
démarrage, on doit lire à peu près ceci :

    wifi 86:00.0: Intel Wi-Fi 7 BE200 (8086:272b, subsystem 8086:00f4, rev 1a)
    wifi: revision 0x472, radio 0x112200, chip id 0x2001910, radio id 0x2001910, otp 0x80000000
    wifi: MAC address 44:38:e8:94:59:0d, radio switch on
    wifi: firmware 101.6e695a70, 2222248 bytes, 29 + 19 + 23 sections
    wifi: loading (image loader 13944 bytes, interrupt MSI-X)...
    wifi: alive after ... ms (ROM after ... ms): status 0xcafe, ...
    wifi: FIRMWARE RUNNING (no scan yet: next step)

Les valeurs de la deuxième et de la troisième ligne sont celles que Linux lit sur ce
PC : si denyx lit les mêmes, il parle bien à la carte.

Si le firmware ne démarre pas, la dernière ligne est `wifi: NOT WORKING, ...`, et
les lignes d'avant montrent l'état des registres de la carte. Une photo de ces
lignes suffit pour chercher la cause. Dans tous les cas le reste de denyx démarre
normalement : le pilote abandonne au bout de trois secondes.

## Étape 1 sur la MediaTek MT7902 : trouver la carte et charger son firmware

### Les fichiers

- `kernel/drivers/wifi/mt7902_hardware.h` : les registres de la carte, la forme des
  anneaux, des commandes et des messages.
- `kernel/drivers/wifi/mt7902_firmware.c` : découpe les deux fichiers du firmware.
- `kernel/drivers/wifi/mt7902.c` : le pilote. Son en-tête raconte tout le démarrage,
  pas à pas.
- `kernel/drivers/wifi/firmware_file.c` : lit en mémoire un fichier de
  `/lib/firmware`. Il ne dépend d'aucune carte ; le pilote Intel pourra s'en servir
  aussi quand il aura été essayé.

### D'où vient ce qu'on sait de la carte

MediaTek ne documente pas la MT7902. La référence est le pilote `mt7921e` de Linux
(dossier `drivers/net/wireless/mediatek/mt76`), qui gère cette carte depuis Linux 7.1 :
c'est lui qui tourne sur le Debian du portable (noyau 7.3.4). MediaTek le publie
sous la licence BSD-3-Clause-Clear, qui permet de reprendre ses registres et ses
structures dans un dépôt public en gardant sa mention : elle est en tête de
`mt7902_hardware.h`.

### Les deux fichiers du firmware

- `WIFI_MT7902_patch_mcu_1_1_hdr.bin`, le *correctif* : il corrige le petit programme
  que la carte a en ROM. On le charge en premier.
- `WIFI_RAM_CODE_MT7902_1.bin`, le *firmware* proprement dit.

Chacun est fait de *régions* : un morceau de programme et l'adresse où il va dans la
mémoire de la carte. Le contenu est chiffré et signé par MediaTek : denyx ne fait
que le transmettre.

Comme pour l'Intel, ces fichiers ne sont pas dans le dépôt. `rootfs/makefile` les
cherche dans `firmware/mediatek/` à la racine du projet (dossier ignoré par Git),
puis dans `/lib/firmware/mediatek/` de ce PC, et les met dans l'image, dans
`/lib/firmware/mediatek/`. Sans eux, l'image se fabrique quand même, sans Wi-Fi pour
le portable.

### Comment la carte reçoit son firmware

C'est l'inverse de l'Intel. L'Intel vient lire son firmware dans la mémoire du PC ;
ici, c'est le pilote qui le *pousse* dans la carte, avec des commandes.

On parle à la carte par des *anneaux* : des tableaux en mémoire partagée, dont
chaque case désigne un tampon. Pour émettre, le pilote remplit une case et avance un
compteur ; la carte lit le tampon et avance le sien. Pour recevoir, on lui laisse des
tampons vides, qu'elle remplit. La MT7902 a :

| Anneau | Sens | Sert à |
|---|---|---|
| émission 0 | PC vers carte | les trames Wi-Fi (plus tard) |
| émission 15 | PC vers carte | les commandes |
| émission 16 | PC vers carte | les morceaux de firmware |
| réception 0 | carte vers PC | les réponses et les messages |
| réception 2 | carte vers PC | les trames reçues (plus tard) |

Le chargement, dans l'ordre :

1. *Prendre la carte.* Elle appartient soit à son firmware, soit au pilote.
2. *La remettre à zéro.* Son processeur repart dans son programme en ROM, qui sait
   seulement recevoir un firmware.
3. *Régler les anneaux* et mettre les échanges en service.
4. *Charger le correctif* : demander le droit de le faire (un « sémaphore »),
   annoncer chaque région (adresse, taille, clé de déchiffrement), l'envoyer par
   paquets de 4 Ko, conclure, rendre le droit.
5. *Charger le firmware* de la même façon, puis donner l'ordre de démarrer.
6. *Attendre* que la carte écrive « prête » dans un registre.
7. *Lui poser une question* : « qui es-tu ? ». C'est la première commande à laquelle
   répond le vrai firmware. Sa réponse contient l'adresse MAC de la carte.

Une contrainte : pour ses anneaux, la carte ne connaît que des adresses sur 32 bits.
Toute la mémoire partagée avec elle doit donc être sous 4 Go. Le noyau donne ses
pages en commençant par le bas de la mémoire, donc c'est le cas au démarrage ; sinon
le pilote le dit et abandonne.

### Ce qui est vérifié, et ce qui ne l'est pas

QEMU n'imite pas cette carte. Sous QEMU, on vérifie seulement que le noyau lit et
découpe bien les deux fichiers :

    make test-mt7902-firmware

Le noyau additionne tous les octets des régions, et `qemu/mt7902_firmware_sum.py`
refait le calcul de son côté : les deux sommes doivent être égales.

Tout le reste (registres, anneaux, commandes) ne s'essaie que sur le portable,
démarré avec la clé. Le premier essai, le 22 décembre 2026, a réussi : correctif
chargé en 25 ms, firmware en 70 ms, prêt après 95 ms, adresse MAC lue.

### L'essai sur le portable

    make usb DEV=/dev/sdX

Puis démarrer le portable sur la clé. Dans la partie « Network » de l'écran de
démarrage, on doit lire à peu près ceci :

    wifi 02:00.0: MediaTek MT7902 (14c3:7902, subsystem 14c3:1ede, rev 01)
    wifi: chip 0x7902, revision 0x00, state 0x...
    wifi: patch ... built 20251212032046a, version 0x8a108a10, ... regions, ... bytes
    wifi: firmware ____000000 built 20251212032127, ... regions, ... bytes
    wifi: loading (interrupt on)...
    wifi: patch loaded in ... ms (... chunks)
    wifi: firmware loaded in ... ms (... chunks), ready after ... ms
    wifi: MAC address ..., ... capabilities, 6 GHz ..., ... interrupts
    wifi: FIRMWARE RUNNING

L'adresse PCI, le sous-système, la révision et les versions sont celles que Linux
affiche sur le portable (`lspci`, `dmesg`) avec les fichiers du 12 décembre 2025.
L'adresse MAC doit être celle que donne `ip link show wlp2s0` sous Debian.

Si le firmware ne démarre pas, la dernière ligne est `wifi: NOT WORKING, ...`, et
les lignes d'avant disent à quelle étape le pilote s'est arrêté, avec l'état des
registres et des anneaux. Une photo de ces lignes suffit pour chercher la cause.
Dans tous les cas le reste de denyx démarre normalement : chaque attente du pilote
est limitée à trois secondes.

Au premier essai, une ligne de plus est apparue : `unexpected message type 7 id 03
(sequence 1)`. C'est le programme en ROM qui accuse réception de la toute première
commande, celle qui le relance (numéro 1). Linux ne l'attend pas non plus et la
jette. Le pilote reconnaît maintenant ces réponses à des commandes dont il
n'attendait rien, et ne les affiche plus.

## Étape 2 : chercher les réseaux

### Ce qui est commun aux deux cartes

Une borne Wi-Fi annonce son existence environ dix fois par seconde par une trame
« beacon » (balise), et répond à qui demande « qui est là ? » par une trame « probe
response » de la même forme. Ces trames sont les mêmes quelle que soit la carte qui
les entend. Leur lecture est donc écrite une seule fois :

- `kernel/net/wifi.h` : ce que les pilotes et, plus tard, la commande `wifi` voient.
- `kernel/net/wifi_scan.c` : lit une annonce et tient la liste des réseaux. Son
  en-tête décrit la trame, octet par octet.

Le pilote d'une carte n'a qu'à appeler `wifi_scan_start()`, puis
`wifi_scan_frame()` pour chaque trame entendue, avec le canal et la force du
signal. Pour chaque réseau, la liste garde :

- le BSSID, l'adresse MAC de la borne. Une box qui émet en 2,4 GHz et en 5 GHz a
  deux BSSID, donc deux lignes ;
- le nom (SSID), vide si la borne le cache ;
- le canal. On prend celui que la borne annonce elle-même, car on entend aussi les
  bornes des canaux voisins ;
- la force du signal en dBm : -40 est très fort, -90 à peine audible ;
- la protection : `open`, `WEP`, `WPA`, `WPA2`, `WPA3`, `802.1X` (un compte par
  personne), `OWE`. Elle se lit dans l'élément « RSN » de l'annonce.

Rien n'y fait confiance à la trame : elle vient de l'air, et n'importe qui peut en
émettre une fausse. Une trame coupée ou mal formée est lue jusqu'où elle est saine.

    make test-wifi-scan

Ce test fabrique de fausses annonces (WPA2 et WPA3, réseau ouvert, nom caché, WEP,
entreprise, trame coupée, doublon) et vérifie la liste obtenue. Il passe aussi une
trame dans le pilote MediaTek, emballée comme la carte les emballe.

### Sur la MediaTek MT7902

C'est le firmware qui cherche : on lui demande, il passe d'un canal à l'autre, et
tout ce qu'il entend nous arrive par l'anneau de réception des trames (le numéro 2,
réglé à l'étape 1 mais resté muet jusqu'ici). Avant de lui demander, il faut
préparer la radio. Le pilote envoie ce que Linux envoie entre « le firmware tourne »
et sa première recherche :

| Commande | Ce qu'elle dit au firmware |
|---|---|
| `CHIP_CONFIG` | à quelles températures te brider |
| `FWLOG_2_HOST` | envoie-nous ton journal |
| `EFUSE_BUFFER_MODE` | lis les réglages d'usine de la radio, ils sont dans la carte |
| (registres du MAC) | taille maximale d'une trame, table des correspondants remise à zéro |
| `PROTECT_CTRL` | à partir de quelle taille protéger une émission |
| `CHIP_CONFIG` | ne t'endors pas |
| `MAC_INIT_CTRL` | allume le MAC, la partie qui reçoit et émet |
| `SET_CHAN_DOMAIN` | voici les canaux permis |
| `SET_RX_PATH` | écoute avec toutes les antennes |
| `RADIO_ON_OFF_CTRL` | allume la radio |
| `SET_RX_FILTER` | applique ton filtre de réception habituel |
| `DEV_INFO_UPDATE` | voici notre adresse MAC |
| `BSS_INFO_UPDATE` | voici une interface de type « station » |
| `START_HW_SCAN` | cherche les réseaux |

Il y a trois familles de commandes, qui ne diffèrent que par leur en-tête : elles
sont décrites dans `mt7902_hardware.h`.

Trois choix pour cette première recherche :

- **On écoute sans rien émettre** (recherche « passive »). La carte reste un moment
  sur chaque canal et attend les balises. C'est plus lent qu'en posant la question,
  mais on n'a besoin de fabriquer aucune trame, et on ne risque pas d'émettre là où
  ce n'est pas permis.
- **La liste des canaux est celle du « monde »**, la plus prudente : 1 à 13 en
  2,4 GHz, 36 à 165 en 5 GHz, rien en 6 GHz. Quand denyx saura dans quel pays il
  est, il pourra en donner une plus large.
- **La recherche se faisait au démarrage** jusqu'au 23 décembre 2026, et bloquait
  l'écran deux secondes. Elle ne se fait plus que sur demande : `wifi scan`, ou
  `wifi auto` lancé par `init` (voir l'étape 3).

Devant chaque trame, la carte pose un descripteur : six mots, puis des groupes
facultatifs. Le pilote y lit le canal où la carte écoutait et la force du signal
de chaque antenne, saute le tout, et donne la trame à `wifi_scan_frame()`.

À la fin, le pilote éteint le MAC : personne ne lirait les trames suivantes.

### Les deux premiers essais : le firmware coupe ses anneaux

Le 22 décembre 2026, deux essais sur le portable se sont arrêtés à la première
commande envoyée après « qui es-tu ? » (`EFUSE_BUFFER_MODE`).

**Premier essai.** `the card did not take the command`. Dans le registre de
configuration des anneaux (`DMA config 5030b870`), les deux bits « échanges en
service » étaient à zéro, alors que le pilote les avait mis à un. C'est la carte
qui les avait effacés : la commande est restée dans son anneau, jamais lue.
Première idée : un firmware qui s'endort. Le pilote a reçu `KeepFullPwr 1` (ne
t'endors pas) et une fonction qui remettait les deux bits.

**Second essai.** La carte a bien lu les commandes (`command 12/12`), mais n'a
répondu à aucune. Et l'état disait autre chose : `ownership 00000000` (elle ne
dort pas, elle est au pilote) et surtout `MCU 00000004`. Ce bit de `MCU_CMD` veut
dire « arrête tes anneaux » : le firmware a vu une erreur chez lui et a commencé à
se réparer. Il attend alors que le pilote le suive pas à pas, et ne fait rien
d'autre en attendant. L'idée du sommeil était donc fausse.

Ce qu'on ne sait pas : pourquoi il se répare. Linux, sur ce même portable, démarre
la carte sans cet incident. Le pilote suit Linux registre par registre ; la seule
différence trouvée est le temps : denyx affichait des lignes entre « qui es-tu ? »
et la commande suivante, alors que Linux enchaîne sans temps mort.

La version suivante fait donc quatre choses, pour qu'un seul essai départage :

- **elle enchaîne comme Linux.** Plus rien ne s'affiche entre le démarrage du
  firmware et la fin de la préparation de la radio, et les deux commandes que Linux
  envoie en premier sont là (températures, puis « envoie-nous ton journal ») ;
- **elle surveille** (`watch`). Avant chaque commande et à chaque tour d'attente,
  elle regarde les deux bits et `MCU_CMD`. Au premier incident elle note l'heure, à
  la microseconde, la commande en cours et l'état des registres ;
- **elle fait la réparation avec le firmware** (`recover`), dans l'ordre que suit
  Linux pour une autre famille de cartes MediaTek (les MT7915) : « mes anneaux sont
  arrêtés », « ils sont refaits », « j'ai fini ». La commande perdue est renvoyée ;
- **elle recommence une fois** si cela ne suffit pas : carte remise à zéro, firmware
  rechargé. Linux le fait jusqu'à dix fois.

Elle garde aussi les deux dernières lignes du journal du firmware, affichées en cas
d'échec : il dit peut-être lui-même ce qui ne va pas.

Comment lire l'écran du prochain essai :

| Ce qu'on voit | Ce que ça veut dire |
|---|---|
| pas de ligne `INCIDENT`, puis `SCAN DONE` | c'était le temps mort |
| `INCIDENT ...`, une ligne `repairs`, puis `SCAN DONE` | le firmware se répare toujours, mais on sait le suivre |
| `INCIDENT ...`, `reset after -1 ms` | il n'a pas répondu à notre premier « arrêté » : registre de réponse à revoir |
| le même `INCIDENT` aux deux essais, à la même commande | la cause est dans ce que le pilote envoie, pas dans le hasard |

Dans la ligne `INCIDENT`, « qui es-tu ? » est la commande 10, les températures la
11, le journal la 12 et `EFUSE_BUFFER_MODE` la 13.

`make test-wifi-scan` suit ce chemin sur de faux registres (de la mémoire). Cela
vérifie que le code ne se perd pas, pas que la carte répond ainsi.

### Le troisième essai : la recherche marche

Le 23 décembre 2026, sur le portable : `SCAN DONE, 8 networks found`. La box de la
maison est en tête, sur ses deux bandes (canal 1 à 2,4 GHz, canal 52 à 5 GHz, WPA2),
puis les réseaux des voisins. La recherche a pris 1,9 seconde.

L'incident est toujours là, et la surveillance l'a daté : 113 ms après le démarrage
du firmware, pendant que le pilote attendait la réponse à `EFUSE_BUFFER_MODE`
(`MCU 00000004`, les deux bits coupés). La réparation a marché du premier coup : le
firmware a répondu « remis à zéro » 12 ms après notre « arrêté », écrit en
`0x54000108`. La commande perdue a été renvoyée et tout le reste a suivi.

Ce que cet essai apprend sur la cause :

- ce n'est pas le temps mort : cette fois les commandes s'enchaînaient ;
- aux deux premiers essais, les anneaux étaient déjà coupés avant même l'envoi de
  `EFUSE_BUFFER_MODE`. L'incident semble donc venir à heure fixe, un dixième de
  seconde après le démarrage, quoi qu'on envoie ;
- Linux a peut-être le même incident sans le voir. Son pilote lit ce bit de
  `MCU_CMD` et n'en fait rien ; à ce moment-là il n'envoie rien pendant un bon
  moment, et le firmware finit peut-être sa réparation seul. Ce n'est pas vérifié.

Deux choses à regarder plus tard, sans urgence : le message `type 7 id 11` que le
firmware envoie de lui-même (sans doute `BSS_ABSENCE`, sans conséquence), et
`1 antennas` : le firmware annonce une seule antenne, à comparer avec ce que dit
`iw phy` sous Debian.

Depuis, les lignes `INCIDENT` sont plus courtes (la photo coupait le bord droit) et
les deux dernières lignes du journal du firmware s'affichent avec elles.

### Ce qui est vérifié, et ce qui ne l'est pas

La liste des réseaux et le déballage d'une trame sont testés sous QEMU. Les commandes
du tableau n'ont jamais tourné sur la carte : elles ont été recopiées du
pilote de Linux et relues, c'est tout.

### L'essai sur le portable

Après les lignes de l'étape 1, on doit lire à peu près ceci :

    wifi: FIRMWARE RUNNING
    wifi: radio on, 2 antennas, listening to every channel (up to 20 s)...
    wifi: ... frames heard in ... ms, ... of them network announcements (... firmware messages)
    wifi:  -48 dBm  ch   6 (2.4 GHz)  WPA2       le-nom-de-la-box  aa:bb:cc:dd:ee:ff
    wifi:  ...
    wifi: ... and ... weaker ones
    wifi: SCAN DONE, ... networks found (not connected yet: next step)

Les douze réseaux les plus forts sont affichés. La box de la maison doit être dans
les premiers, avec le même canal et la même protection que dans `nmcli dev wifi`
sous Debian.

Si quelque chose ne va pas, la dernière ligne est `wifi: SCAN FAILED while ...`, et
dit pendant quelle commande. Des lignes `unexpected message` peuvent apparaître :
ce sont des messages que le firmware envoie de lui-même et que le pilote ne connaît
pas encore. Elles sont utiles sur la photo.

## Étape 3 : se connecter à la box

### Qui fait quoi

Denis l'a fixé le 23 décembre 2026 : le pilote se charge dans le noyau (ring 0), la
connexion se fait depuis un programme (ring 3), par une commande, une fois qu'on
est entré dans son compte. Et si les paramètres de connexion sont déjà là, la
connexion se fait toute seule.

| | Où | Ce qu'il fait |
|---|---|---|
| Le pilote | noyau | démarrer la carte, chercher les réseaux quand on le demande, s'associer à une box, émettre et recevoir des trames, recevoir les clés de chiffrement |
| `wifi` | programme | `wifi` (l'état), `wifi scan`, `wifi connect NUMÉRO` ou `NOM`, `wifi disconnect` ; c'est lui qui fait l'échange WPA2 |
| `/etc/wifi.conf` | fichier | le réseau choisi et sa clé, pour se reconnecter au démarrage |

Pourquoi l'échange WPA2 dans un programme : c'est du calcul et un petit protocole,
rien qui demande les droits du noyau. Une erreur là ne plante qu'un programme. Linux
fait pareil (`wpa_supplicant`). Et le programme a déjà BearSSL pour SHA-1 et AES.

Choix proposés, à confirmer par Denis :

- `/etc/wifi.conf` garde la clé de 256 bits calculée à partir du mot de passe, pas
  le mot de passe lui-même. Elle ne sert que pour ce réseau, et la calculer prend
  du temps (8192 SHA-1), autant ne le faire qu'une fois. Le fichier n'est lisible
  que par root ;
- le mot de passe se tape dans denyx. Il ne passe ni par le dépôt ni par une image
  de clé. **Décidé par Denis (23 décembre 2026) : il s'affiche pendant la saisie**,
  pour voir ce qu'on tape ;
- **décidé par Denis aussi** : `wifi scan` met un numéro devant chaque réseau, et
  `wifi connect NUMÉRO` s'en sert. Le numéro vaut pour la dernière liste affichée ;
- se connecter change le réseau de toute la machine : il faut être root
  (`sudo wifi connect NOM`). `wifi scan` et `wifi status` sont pour tout le monde ;
- la connexion automatique est un service lancé une fois par `init` au démarrage
  (`wifi auto`), donc avant même le login.

### Ce qui est écrit : le calcul WPA2

`user/lib/wpa/` (`wpa.h`, `wpa.c`), essayé par `make test-wpa` (`user/bin/wpatest.c`).

Le mot de passe ne circule jamais. La box et l'appareil prouvent chacun qu'ils le
connaissent, en quatre messages (« 4-way handshake ») :

1. la box envoie un nombre aléatoire ;
2. l'appareil tire le sien. Avec le mot de passe, les deux adresses et les deux
   nombres, chaque côté calcule les mêmes trois clés. L'appareil envoie son nombre,
   signé avec la première clé ;
3. la box vérifie la signature (bon mot de passe), et envoie la clé de groupe,
   chiffrée avec la deuxième clé et signée ;
4. l'appareil vérifie la signature (c'est la vraie box) et accuse réception. La
   troisième clé est donnée à la carte, qui chiffre tout ensuite.

`wpa_receive` prend un message de la box et rend la réponse à envoyer, plus ce
qu'il faut faire des clés. Elle ne touche ni à la carte ni au noyau, d'où le test
sans radio : le programme de test joue la box. Il vérifie les calculs avec les
valeurs d'exemple de la norme, un échange entier, et ce qui doit être refusé
(mauvais mot de passe, message rejoué, message modifié). Un message 3 répété ne
redonne pas la clé à la carte : c'est la parade à l'attaque « KRACK ».

Seul WPA2 à mot de passe avec CCMP est géré. WPA3, WPA (TKIP) et WEP ne le sont pas.

### Ce qui est écrit : `wifi scan`

Le premier passage du ring 3 au ring 0 pour le Wi-Fi.

| Morceau | Fichier | Rôle |
|---|---|---|
| L'appel système `SYS_WIFI` | `common/syscall.h`, `kernel/syscall/syscall.c` | `WIFI_GET` (la carte), `WIFI_SCAN` (chercher), `WIFI_NETWORKS` (lire la liste) |
| La carte vue du noyau | `kernel/net/wifi.c`, `struct wifi_device` | le pilote s'y inscrit une fois sa carte démarrée ; une seule recherche à la fois |
| La fonction `wifi()` | `user/lib/libc` (`denyx/network.h`) | l'appel système, pour les programmes |
| La commande | `user/bin/wifi.c` | `wifi` (la carte), `wifi scan` (la liste) |

Le pilote MediaTek s'inscrit dès que le firmware tourne, sans chercher (ligne
« wifi: READY » au démarrage). Pour `wifi scan`, il rallume le MAC, écoute, puis
l'éteint (`scan_again`). Si la recherche échoue, la raison s'affiche à l'écran, et
`wifi` seul la redonne.

Une recherche qui n'entend pas une seule trame est refaite une fois. C'est arrivé
le 23 décembre 2026 à la recherche du démarrage (« 0 frames heard in 1955 ms »),
juste après que le firmware s'était réparé, alors que la recherche suivante a tout
entendu. La cause n'est pas connue.

`make test-wifi-command` l'essaie sous QEMU avec une fausse carte (`wifi_test_device`),
qui « entend » les six réseaux du test de la liste, et dont une borne accepte
l'association.

### Ce qui est écrit : s'associer (`wifi connect`)

Avant les clés, la borne doit nous accepter : deux questions, deux réponses
(authentification, puis association). `sudo wifi connect 1` le fait avec la borne
numéro 1 de la dernière liste, montre ce qui est passé, puis quitte la borne :
l'échange des clés n'est pas encore branché, et sans lui la borne nous renverrait
au bout de quelques secondes.

| Morceau | Fichier | Rôle |
|---|---|---|
| Les trames | `kernel/net/wifi_join.c` | fabriquer les deux demandes, lire les réponses et les renvois ; les mêmes pour toutes les cartes ; vérifié par `make test-wifi-scan` |
| L'appel système | `WIFI_CONNECT`, `WIFI_DISCONNECT` (root) | `kernel/net/wifi.c` retrouve la borne dans la liste et appelle le pilote |
| Le pilote | `join` et `leave` dans `mt7902.c` | tout ce qui dépend de la carte |

Ce que fait le pilote MediaTek, dans l'ordre de Linux (mac80211 et `mt7921`) :

| Étape | Commande au firmware | Dans Linux |
|---|---|---|
| Décrire la borne (une « station » dans la case 1 de sa table) | UNI `STA_REC_UPDATE` (0x03), état 0 | `mt7921_mac_sta_add` |
| Rester sur son canal | UNI `ROC` (0x27), puis attendre le message « accordé » | `mt7921_set_roc` |
| Émettre la demande d'authentification, attendre la réponse | une trame par l'anneau d'émission 0 | `mt76_connac2_mac_write_txwi` |
| Pareil pour l'association | | |
| Déclarer le réseau : son adresse, son canal | UNI `BSS_INFO_UPDATE` (0x02), deux fois | `mt76_connac_mcu_uni_add_bss` |
| Redécrire la borne, état « associé », avec notre numéro | UNI `STA_REC_UPDATE` | `mt7921_mac_sta_event` |
| Attendre 1,5 s le premier message de l'échange des clés | rien : on écoute | |

C'est la première fois que denyx **émet** une trame. Devant elle, 64 octets : le
descripteur d'émission, puis l'adresse de la trame en mémoire. Les trames de gestion
partent au débit le plus lent (1 Mb/s en 2,4 GHz, 6 Mb/s en 5 GHz), le plus sûr.

On n'annonce à la borne que les débits simples, jusqu'à 54 Mb/s : ni 802.11n, ni
ac, ni ax. C'est plus lent que ce que la carte sait faire, mais bien plus court à
écrire ; les débits rapides viendront quand la connexion marchera.

**Marche sur le portable** (23 décembre 2026, du premier coup) : `wifi scan` a
refait une recherche (9 réseaux), puis `sudo wifi connect 1` s'est associé à la
Bbox en 2,4 GHz, canal 1. Deux trames émises, deux comptes rendus de la carte,
« ASSOCIATED » avec le numéro 22, et le premier message de l'échange des clés reçu
de la box.

Si `wifi connect` échoue pendant l'association, l'écran montre quatre lignes « join: » :

| Ligne | Ce qu'elle dit |
|---|---|
| `channel granted N (status S) in T ms` | le firmware a-t-il donné le canal ; `granted 0` : jamais |
| `F frames sent, R reports (errors E), X freed` | nos trames sont-elles parties ; `errors 1` : la borne n'a pas acquitté ; `0 reports` : la carte n'a rien émis |
| `heard H frames, A from it (kinds K), M key messages` | entend-on la borne ; `kinds` a un bit par sorte de trame (bit 8 : ses balises, bit 11 : réponse d'authentification, bit 1 : réponse d'association, bit 18 : des données) |
| `auth a code c, assoc a code c, left l code c` | ses réponses, et son renvoi éventuel |

### Ce qui est écrit : l'échange des clés

`sudo wifi connect 1` va maintenant jusqu'aux clés :

1. il demande le mot de passe du réseau, **affiché pendant la saisie**, et en tire
   la clé de 256 bits (c'est le calcul long : 8192 SHA-1) ;
2. il demande au noyau de s'associer (`WIFI_CONNECT`) ;
3. il fait l'échange des quatre messages avec `user/lib/wpa`. Le noyau ne fait que
   porter les messages : `WIFI_RECEIVE` rend le prochain message de la box,
   `WIFI_SEND` envoie notre réponse ;
4. il donne les deux clés à la carte (`WIFI_SET_KEYS`), qui chiffre et déchiffre
   ensuite elle-même ;
5. il retient le réseau dans `/etc/wifi.conf` (voir plus bas) ;
6. il reste connecté : voir « `wlan0` » plus bas.

| Morceau | Où | Rôle |
|---|---|---|
| La boîte aux lettres | `kernel/net/wifi.c` | garde les messages de clé de la box jusqu'à ce que `wifi` les lise |
| `listener` | `mt7902.c` | le thread « wifi » du noyau, qui lit la carte tant qu'on est associé ; `WIFI_RECEIVE` ne fait qu'attendre la boîte aux lettres |
| `send_key_message` | `mt7902.c` | une trame de données, par la file des données de la carte : en clair pendant le premier échange, chiffrée ensuite si la box nous a écrit chiffré |
| `set_keys` | `mt7902.c` | UNI `STA_REC_UPDATE` avec la boîte `STA_REC_KEY_V2` (17), chiffrement 5 (CCMP) : la clé de nos trames dans la case de la box (1), la clé de groupe dans la nôtre (19) ; `mt76_connac_mcu_add_key` dans Linux |

Le canal demandé pour s'associer est gardé jusqu'à la fin de l'échange, comme le
fait Linux, puis rendu.

`/etc/wifi.conf`, lisible par root seul :

```
ssid=NOM-DU-RESEAU
psk=64 chiffres hexadécimaux
```

Il n'est écrit qu'après un échange réussi, donc avec un mot de passe vérifié par la
box. La fois suivante, `wifi connect` s'en sert sans rien demander. `sudo wifi
forget` l'efface. C'est aussi ce fichier que lira la connexion automatique.

Un mauvais mot de passe : la box ne le dit pas, elle ignore notre réponse et répète
son premier message, puis nous renvoie. `wifi` affiche alors « wrong password? ».

Ce que `wifi` ne vérifie pas encore : que la box annonce dans son troisième message
la même protection que dans ses balises (`wpa_session.ap_rsn`). Il faudrait garder
cet élément pendant la recherche.

`make test-wifi-command` essaie tout cela sous QEMU : le programme de test joue la
box (`user/lib/wpa/test_ap.h`) face à la vraie commande `wifi`, par trois appels
réservés à la fausse carte (`WIFI_TEST_...`). Bon mot de passe, clé retenue,
mauvais mot de passe.

**Marche sur le portable** (23 décembre 2026, du premier coup) avec la Bbox en
2,4 GHz : « CONNECTED », clés acceptées par la carte, réseau retenu, et deux trames
chiffrées de la box lues par la carte en deux secondes, aucune illisible.

**Ne marche pas en 5 GHz sur le canal 52** (même essai) : le firmware accorde le
canal (287 ms), on entend les balises de la box (6 trames), mais nos trois demandes
d'authentification ne partent pas : aucun compte rendu de la carte, aucun tampon
rendu. Piste non vérifiée : les canaux 52 à 144 sont partagés avec les radars
(« DFS »), et le firmware refuse peut-être d'y émettre tant qu'on ne lui a pas dit
dans quel pays on est avec les bons drapeaux (`set_channel_domain`, et dans Linux
`mt7921_mcu_set_clc`). À reprendre après `wlan0`.

### Ce qui est écrit : `wlan0`, les données

Avec les clés, la carte devient une carte réseau comme une autre pour le reste du
noyau : `wlan0` (`struct net_device`, voir `kernel/net/net.h`). Elle est déclarée
au démarrage, « sans câble ». Quand `wifi` a donné les clés, le pilote dit que le
câble est branché (`net_link_changed`), et la pile réseau demande aussitôt une
adresse à la box, comme pour une carte filaire (DHCP, `kernel/net/dhcp.c`).

| Morceau | Où | Rôle |
|---|---|---|
| Traduire | `kernel/net/wifi_data.c` | une trame Ethernet devient une trame de données Wi-Fi vers la box, et l'inverse. Rien n'y dépend de la carte. Testé au démarrage en mode test |
| Émettre | `net_send`, `send_frame` dans `mt7902.c` | la trame part avec le bit « à chiffrer » (`TXD3_PROTECT_FRAME`) : la carte ajoute elle-même l'en-tête de chiffrement et chiffre, avec la clé rangée dans la case de la box |
| Les tampons | `take_slot` | 64 tampons d'émission. Le numéro du tampon sert de jeton, que la carte rend quand la trame est partie (message `TX_FREE`). Sans nouvelle pendant deux secondes, on reprend le tampon quand même |
| Recevoir | `on_join_frame` | la carte déchiffre et dit si elle a réussi (`RXD1`). Une trame en clair ne monte jamais dans le réseau, sauf un message de clé pendant le premier échange |
| Écouter | `listener` | le thread « wifi » lit les anneaux de la carte tant qu'on est associé |
| Un seul à la fois | `c->busy` | un verrou : le thread d'un programme, celui du réseau et `listener` ne parlent jamais à la carte en même temps |

Le débit. Les trames de gestion et les messages de clé partent au débit le plus
lent (1 Mb/s en 2,4 GHz), le plus sûr. Pour les données, on laisse la carte choisir
parmi les débits annoncés (jusqu'à 54 Mb/s), comme le fait Linux. Comme cela n'a
jamais touché la vraie carte, `wifi connect` se méfie : si aucune adresse n'arrive
en 8 secondes, il affiche les compteurs, passe les données au débit le plus lent
(`WIFI_SLOW`) et attend encore 12 secondes. L'écran dit alors lequel des deux marche.

Rester connecté. La box change de temps en temps la clé des trames envoyées à tout
le monde, et il faut lui répondre avec les clés de l'échange. C'est la commande
`wifi` qui les connaît : après « CONNECTED », un processus enfant reste en
arrière-plan et attend ces messages (`keep` dans `user/bin/wifi/wifi.c`). Il finit
quand on fait `sudo wifi disconnect`, ou quand la box nous renvoie.

`wifi` sans argument montre la connexion, l'adresse et les compteurs ; `ifconfig`
montre `wlan0` comme les autres cartes.

### Ce qui est écrit : la connexion automatique

`/etc/init.conf` lance `wifi auto` au démarrage. S'il y a un réseau retenu dans
`/etc/wifi.conf`, il cherche les réseaux et s'y connecte sans rien demander ; si la
box n'y est pas, il cherche de nouveau, quatre fois en tout. Il reste ensuite le
processus qui garde la connexion. Ce qu'il écrit va dans `/run/log/wifi` ;
`service` montre son état.

Tout cela se passe pendant qu'on se présente à `login`, et rien ne s'écrit à
l'écran : le noyau n'annonce pas l'adresse de `wlan0` (`quiet` dans
`struct net_device`), car la ligne tombait sur l'invite du shell, ou au milieu
d'une commande en cours de saisie. À la place, l'écran d'accueil dit où en est le
Wi-Fi (« searching for networks... », « connecting to NOM... », « waiting for an
address », puis l'adresse), d'après `activity` dans `struct wifi_info`, et `wifi`
le redit à tout moment.

### Ne pas retaper le mot de passe quand la clé USB est refaite

`make usb` efface toute la clé, donc aussi `/etc/wifi.conf`. Pour ne pas redonner
le mot de passe à chaque fois, le PC qui fabrique la clé garde le réseau pour lui :

```
make wifi-key              une fois : demande le nom du réseau et son mot de passe
make usb DEV=/dev/sdX      à chaque clé : rien à redonner
```

`make wifi-key` (`usbkey/wifi_key.py`) écrit `local/etc/wifi.conf`, au format de
denyx : le nom, et la clé tirée du mot de passe. Le dossier `local/` a la forme de
la racine de denyx, et n'est pas dans le dépôt (`.gitignore`). `make usb`
(`usbkey/add_local.py`) en copie le contenu dans une image à part,
`build/denyx-usb.img`, et c'est elle qui va sur la clé. Sur la clé, ces fichiers
sont à root et lisibles par lui seul. L'image de `make image`, qui sert aux tests,
n'en contient rien.

Au premier démarrage de la clé, `wifi auto` trouve le réseau et s'y connecte,
avant même qu'on ait créé son compte.

**Marche sur le portable** (23 décembre 2026, Bbox en 2,4 GHz, adaptateur RJ45
débranché) : `wlan0` a reçu son adresse, un `wget` du site de Denis en https est
arrivé au bout, et denyx s'est reconnecté seul après un redémarrage. Il n'y a pas eu
de photo de cet essai : on ne sait pas si les données passent au débit choisi par
la carte ou s'il a fallu retomber au plus lent. `wifi` le dit, par « (lowest rate) »
sur la ligne « data frames ».

Ce qui manque, connu :

- se reconnecter tout seul quand la connexion est perdue ;
- refuser une trame chiffrée rejouée (le numéro de chaque trame est dans `RXD`,
  on ne le compare pas encore) ;
- les débits rapides (HT, VHT, HE) et les trames groupées ;
- le 5 GHz sur les canaux partagés avec les radars, le 6 GHz, les réseaux au nom
  caché.

### Ce qui reste, dans l'ordre

Rien de ceci n'est commencé : chaque point attend que Denis le demande.

1. Comprendre pourquoi rien ne part en 5 GHz sur le canal 52.
2. Les réseaux au nom caché.
3. Se reconnecter tout seul, refuser les trames rejouées.
4. Les débits rapides.
