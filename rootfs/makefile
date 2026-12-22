# rootfs : l'arborescence du système, assemblée dans build/rootfs/
#
# Ce dossier est la racine « / » de denyx : rootfs/etc/motd devient /etc/motd. Pour
# ajouter un fichier ou un dossier au système, il suffit de le poser ici.
# S'y ajoutent /bin, avec les programmes de la brique user, /usr, avec ce qu'il faut au
# compilateur tcc (brique user/tcc), et les dossiers vides où le noyau installe ce qui
# n'est pas sur le disque :
#   dev   les périphériques        proc  l'état du système
#   tmp, run   des fichiers en mémoire, perdus à l'extinction
#
# usr/share/pictures contient deux images pour essayer la commande img. make_pictures.py
# les a fabriquées ; comme le makefile, il n'est pas dans un dossier et reste donc ici.
#
# Il n'y a ici ni utilisateur ni mot de passe : denyx les demande au premier démarrage.
# rights.conf dit à qui sera chaque fichier : la brique usbkey l'applique.
#
# build/rootfs/ est donc le contenu exact de la partition système : la brique usbkey
# en fait une partition ext2.
#
# Un seul fichier ne vient pas du projet : le microcode de la carte Wi-Fi Intel BE200,
# que le noyau lui donne à chaque démarrage (kernel/drivers/wifi/). C'est un programme
# d'Intel, publié sans ses sources. Sa licence (lib/firmware/LICENCE.iwlwifi_firmware)
# permet de le redistribuer tel quel, mais on le laisse hors du dépôt : on prend celui
# de ce PC, là où Linux range les siens, compressé (.zst) ou non. S'il manque, l'image
# est faite sans lui, et denyx dira « no firmware file ».
#
# De même pour la carte MediaTek MT7902 du portable, dont le firmware tient en deux
# fichiers (lib/firmware/mediatek/, licence lib/firmware/LICENCE.mediatek). Ce PC n'a pas
# cette carte et Linux n'y a donc pas forcément ces fichiers : on les cherche d'abord dans
# firmware/mediatek/ à la racine du projet (hors du dépôt, voir .gitignore), où l'on pose
# ceux du portable ou de linux-firmware, puis là où Linux range les siens.
include ../common.mk

FIRMWARE_FROM = /lib/firmware
FIRMWARE      = iwlwifi-gl-c0-fm-c0-c101.ucode
FIRMWARE_FILE := $(firstword $(wildcard $(FIRMWARE_FROM)/$(FIRMWARE) $(FIRMWARE_FROM)/$(FIRMWARE).zst))

MEDIATEK_FROM  = $(ROOT)/firmware/mediatek /lib/firmware/mediatek
MEDIATEK       = WIFI_MT7902_patch_mcu_1_1_hdr.bin WIFI_RAM_CODE_MT7902_1.bin
# Pour chaque fichier, le premier trouvé, compressé (.zst, .xz) ou non
MEDIATEK_FILES := $(foreach f,$(MEDIATEK),$(firstword $(wildcard \
                    $(foreach d,$(MEDIATEK_FROM),$(d)/$(f) $(d)/$(f).zst $(d)/$(f).xz))))

PROGRAMS = $(BUILD)/user/programs
# De quoi compiler dans denyx (/usr/include, /usr/lib, /usr/src) : préparé par la brique
# user/tcc, dans un dossier qui a déjà la forme de la partition
TOOLCHAIN = $(BUILD)/user/tcc/rootfs
FOLDERS  := $(patsubst %/,%,$(wildcard */))
DONE     = $(BUILD)/rootfs.done

# Dossiers compris : un fichier retiré change la date de son dossier
CONTENT := $(shell find $(FOLDERS) $(PROGRAMS) $(TOOLCHAIN))

all: $(DONE)
	$(NOTHING)

# On repart d'un dossier vide, pour ne pas garder un fichier retiré du projet
$(DONE): $(CONTENT) $(FIRMWARE_FILE) $(MEDIATEK_FILES) makefile ../common.mk
	$(call say,ROOT,$(ROOTFS))
	$(Q)rm -rf $(ROOTFS)
	$(Q)mkdir -p $(addprefix $(ROOTFS)/,bin dev proc tmp run)
	$(Q)cp -r $(FOLDERS) $(ROOTFS)/
	$(Q)cp $(PROGRAMS)/* $(ROOTFS)/bin/
	$(Q)cp -r $(TOOLCHAIN)/. $(ROOTFS)/
ifeq ($(FIRMWARE_FILE),)
	@echo "  NOTE  no $(FIRMWARE) in $(FIRMWARE_FROM): image without the Wi-Fi firmware"
else ifeq ($(suffix $(FIRMWARE_FILE)),.zst)
	$(Q)zstd -d -q -f $(FIRMWARE_FILE) -o $(ROOTFS)/lib/firmware/$(FIRMWARE)
else
	$(Q)cp $(FIRMWARE_FILE) $(ROOTFS)/lib/firmware/$(FIRMWARE)
endif
ifneq ($(words $(MEDIATEK_FILES)),$(words $(MEDIATEK)))
	@echo "  NOTE  no MT7902 firmware in $(MEDIATEK_FROM): image without it"
else
	$(Q)mkdir -p $(ROOTFS)/lib/firmware/mediatek
	$(Q)for f in $(MEDIATEK_FILES); do \
	    case $$f in \
	    *.zst) zstd -d -q -f $$f -o $(ROOTFS)/lib/firmware/mediatek/$$(basename $$f .zst) ;; \
	    *.xz)  xz -d -c $$f > $(ROOTFS)/lib/firmware/mediatek/$$(basename $$f .xz) ;; \
	    *)     cp $$f $(ROOTFS)/lib/firmware/mediatek/ ;; \
	    esac || exit 1; \
	done
endif
	$(Q)touch $@

.PHONY: all
