# denyx : makefile maître. Il ne compile rien, il appelle les briques.
#   make             construit toutes les briques dans build/
#   make boot        construit une seule brique
#   make run         démarre QEMU (firmware OVMF) dans une fenêtre
#   make run RES=1920x1080   même chose, avec une autre résolution
#   make test        démarre sans fenêtre et vérifie que le message apparaît
#   make test-crash  provoque des plantages et vérifie le rapport du noyau
#   make test-memory remplit, vérifie et libère toute la mémoire
#   make test-smp    fait travailler 8 processeurs en même temps
#   make test-sched  vérifie le partage du temps entre les threads
#   make test-keyboard  tape une phrase au clavier et vérifie sa lecture
#   make test-usb-keyboard  la même phrase sur un clavier USB, derrière un hub
#   make test-usb-hotplug  branche et débranche des claviers USB
#   make test-no-keyboard  démarre sans clavier PS/2
#   make test-files  vérifie les fichiers et les dossiers
#   make test-usb-disk  lit toute une clé USB et vérifie les données
#   make test-usb-late  branche la clé après le démarrage
#   make test-no-root   démarre sans partition système : console de secours
#   make test-ext2      écrit des fichiers sur la partition ext2, Linux vérifie
#   make test-shell  tape des commandes dans le shell
#   make test-login  crée un compte au premier démarrage, puis rentre
#   make test-sudo   lance une commande au nom de root avec sudo, au clavier
#   make test-init   vérifie init et ses services
#   make test-user   éprouve les processus et les appels système
#   make test-libc   vérifie la libc : printf, strtol, qsort, FILE, le temps...
#   make test-img    affiche des images et retrouve leurs pixels dans l'écran de QEMU
#   make test-screenshot  fait une capture d'écran et la compare à l'écran de QEMU
#   make test-tcc    compile des programmes dans denyx avec tcc, et tcc lui-même
#   make test-network   éprouve le réseau (DHCP, ping, UDP, TCP) avec la carte igb
#   make test-usb-network  une carte réseau USB (ECM, comme un adaptateur vers Ethernet)
#   make test-usb-network-rndis  la même en RNDIS, comme un téléphone qui partage sa connexion
#   make test-usb-network-hub    la même derrière un hub
#   make test-wifi-firmware  lit le microcode de la carte Wi-Fi sur le disque
#   make test-mt7902-firmware  de même pour les deux fichiers de la carte MediaTek
#   make test-wifi-scan        la liste des réseaux Wi-Fi, avec de fausses annonces
#   make test-wifi-command     la commande wifi, avec une fausse carte
#   make test-wpa              WPA2 : les clés et l'échange des quatre messages, sans carte
#   make test-ssh       poll, puis le client ssh contre un serveur de test (qemu/ssh_server.py)
#   make test-ssh-keys  une session ssh tapée au clavier, avec un écran plein comme celui de vim
#   make sdk         prépare build/sdk/ : denyx-cc, pour compiler sur ce PC avec clang
#   make image       fabrique build/denyx.img, l'image pour clé USB
#   make usb DEV=/dev/sdX   écrit cette image sur une clé USB (efface la clé), avec en
#                    plus les fichiers privés de local/ (voir usbkey/add_local.py)
#   make wifi-key    retient le réseau Wi-Fi de la maison dans local/etc/wifi.conf :
#                    denyx s'y connectera tout seul avec les prochaines clés USB
#   make clean       efface build/
#   make V=1         montre les commandes complètes (avec toutes les cibles)
#
# Contrat d'une brique : un dossier avec un makefile qui
#   - inclut ../common.mk
#   - range ses fichiers intermédiaires dans $(BUILD)/<brique>
#   - pose dans $(ESP) ce qui va sur la partition de démarrage ; ce qui va sur la
#     partition système passe par la brique rootfs, dans $(ROOTFS)
include common.mk

# Ajouter une brique = créer son dossier et l'inscrire ici
MODULES = boot kernel user/lib/libc user/lib/ssl user user/tcc rootfs sdk

all: $(MODULES)

# $(MAKE) -C dossier : lancer un autre make dans ce dossier. On le lance à
# chaque fois, et c'est lui qui sait s'il y a quelque chose à refaire.
$(MODULES):
	@$(MAKE) -C $@

# rootfs assemble /bin avec les programmes que user fabrique, et /usr avec ce que
# user/tcc prépare pour compiler dans denyx
rootfs: user user/tcc
# ... et les programmes se lient à la bibliothèque de libc, et à BearSSL pour https
user: user/lib/libc user/lib/ssl
user/lib/ssl: user/lib/libc
# tcc est un programme comme les autres, et il recopie la libc pour s'en servir dans denyx
user/tcc: user/lib/libc
# sdk rassemble la libc et BearSSL pour compiler sur le PC, hors du projet
sdk: user/lib/libc user/lib/ssl

image: $(MODULES)
	@$(MAKE) -C usbkey

# Tout démarre sur l'image, vue comme une clé USB
TESTS = test test-memory test-smp test-sched test-keyboard test-usb-keyboard \
        test-usb-hotplug test-no-keyboard test-files test-shell test-shell-language \
        test-edit test-jobs test-login test-sudo test-init test-user test-libc test-tcc \
        test-usb-disk test-usb-late test-no-root test-ext2 test-poweroff test-reboot test-edit-file test-less test-top test-img test-screenshot test-consoles \
        test-network test-usb-network test-usb-network-rndis test-usb-network-hub test-wifi-firmware test-mt7902-firmware test-wifi-scan test-wifi-command test-wpa test-ssh test-ssh-keys test-crash
run $(TESTS): image
	@$(MAKE) -C qemu $@

# Sans DEV, affiche les disques USB branchés. Les vérifications sont dans le
# script. Pas de « sudo make » : le script demande sudo juste pour écrire.
#
# La clé reçoit l'image, plus ce que ce PC garde pour lui dans local/ (hors du
# dépôt) : build/denyx-usb.img. L'image des tests, elle, n'en contient rien.
LOCAL   = local
USB_IMG = $(BUILD)/denyx-usb.img
usb: image
	@python3 usbkey/add_local.py $(IMG) $(USB_IMG) $(LOCAL)
	@usbkey/write_usb.sh $(USB_IMG) '$(DEV)'

# Le mot de passe se tape ici, sur ce PC, une fois pour toutes
wifi-key:
	@python3 usbkey/wifi_key.py $(LOCAL)/etc/wifi.conf

clean:
	$(call say,CLEAN,$(BUILD))
	$(Q)rm -rf $(BUILD)

# .PHONY : ce sont des noms de commandes, pas des fichiers. Indispensable ici,
# car « boot », « kernel » et « user » sont aussi des dossiers qui existent.
.PHONY: all $(MODULES) image usb wifi-key run $(TESTS) clean
