# os-fi : makefile maître. Il ne compile rien, il appelle les briques.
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
#   make image       fabrique build/os-fi.img, l'image pour clé USB
#   make usb DEV=/dev/sdX   écrit cette image sur une clé USB (efface la clé)
#   make run-image   comme run, mais démarre sur l'image, vue comme une clé USB
#   make test-image  comme test, mais sur l'image
#   make clean       efface build/
#   make V=1         montre les commandes complètes (avec toutes les cibles)
#
# Contrat d'une brique : un dossier avec un makefile qui
#   - inclut ../common.mk
#   - range ses fichiers intermédiaires dans $(BUILD)/<brique>
#   - pose dans $(ESP) ce qui doit se trouver sur le disque de démarrage
include common.mk

# Ajouter une brique = créer son dossier et l'inscrire ici (user...)
MODULES = boot kernel

all: $(MODULES)

# $(MAKE) -C dossier : lancer un autre make dans ce dossier. On le lance à
# chaque fois, et c'est lui qui sait s'il y a quelque chose à refaire.
$(MODULES):
	@$(MAKE) -C $@

image: $(MODULES)
	@$(MAKE) -C usb

run test test-memory test-smp test-sched test-keyboard test-usb-keyboard test-usb-hotplug test-no-keyboard test-crash: $(MODULES)
	@$(MAKE) -C qemu $@

# Sans DEV, affiche les disques USB branchés. Les vérifications sont dans le
# script. Pas de « sudo make » : le script demande sudo juste pour écrire.
usb: image
	@usb/write_usb.sh $(IMG) '$(DEV)'

run-image test-image: image
	@$(MAKE) -C qemu $@

clean:
	$(call say,CLEAN,$(BUILD))
	$(Q)rm -rf $(BUILD)

# .PHONY : ce sont des noms de commandes, pas des fichiers. Indispensable ici,
# car « boot », « kernel » et « usb » sont aussi des dossiers qui existent.
.PHONY: all $(MODULES) image usb run test test-memory test-smp test-sched test-keyboard \
        test-usb-keyboard test-usb-hotplug test-no-keyboard test-crash run-image test-image clean
