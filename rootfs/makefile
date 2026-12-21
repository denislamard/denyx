# rootfs : l'arborescence du système, assemblée dans build/rootfs/
#
# Ce dossier est la racine « / » de denyx : rootfs/etc/motd devient /etc/motd. Pour
# ajouter un fichier ou un dossier au système, il suffit de le poser ici.
# S'y ajoutent /bin, avec les programmes de la brique user, et les dossiers vides
# où le noyau installe ce qui n'est pas sur le disque :
#   dev   les périphériques        proc  l'état du système
#   tmp, run   des fichiers en mémoire, perdus à l'extinction
#
# Il n'y a ici ni utilisateur ni mot de passe : denyx les demande au premier démarrage.
# rights.conf dit à qui sera chaque fichier : la brique usbkey l'applique.
#
# build/rootfs/ est donc le contenu exact de la partition système : la brique usbkey
# en fait une partition ext2.
include ../common.mk

PROGRAMS = $(BUILD)/user/programs
FOLDERS  := $(patsubst %/,%,$(wildcard */))
DONE     = $(BUILD)/rootfs.done

# Dossiers compris : un fichier retiré change la date de son dossier
CONTENT := $(shell find $(FOLDERS) $(PROGRAMS))

all: $(DONE)
	$(NOTHING)

# On repart d'un dossier vide, pour ne pas garder un fichier retiré du projet
$(DONE): $(CONTENT) makefile ../common.mk
	$(call say,ROOT,$(ROOTFS))
	$(Q)rm -rf $(ROOTFS)
	$(Q)mkdir -p $(addprefix $(ROOTFS)/,bin dev proc tmp run)
	$(Q)cp -r $(FOLDERS) $(ROOTFS)/
	$(Q)cp $(PROGRAMS)/* $(ROOTFS)/bin/
	$(Q)touch $@

.PHONY: all
