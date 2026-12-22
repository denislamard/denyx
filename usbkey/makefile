# usbkey : l'image disque, pour une clé USB et pour QEMU
#
# denyx.img contient une table de partitions GPT et deux partitions :
#   secteur 0       « MBR protecteur », pour les vieux outils
#   secteur 1...    GPT : la liste des partitions (avec une copie à la fin)
#   secteur 2048    partition de démarrage, 64 Mo en FAT32 : le contenu de
#                   build/esp/, c'est-à-dire le chargeur et le noyau, les seuls
#                   fichiers que le firmware sait lire (2048 = 1 Mo, alignement)
#   secteur 133120  partition système, 64 Mo en ext2 : le contenu de
#                   build/rootfs/. Le noyau la reconnaît à son nom, DENYX-ROOT, et
#                   la monte sur « / ». Il n'écrit dans aucune autre.
# type=U : « EFI System Partition », le type que le firmware recherche.
# mkfs.fat -s 1 : clusters de 512 octets, car FAT32 en exige au moins 65525.
# mkfs.ext2 -d : remplie avec ce dossier ; -m 0 : pas de place réservée à root ;
#           -O : sans l'index des dossiers
# set_rights.py : donne ensuite à chaque fichier le propriétaire et les droits écrits
#           dans rootfs/rights.conf. Depuis Linux, il faut donc sudo pour les modifier.
# Tout se passe dans des fichiers : ni root, ni disque réel.
include ../common.mk

# Fichiers intermédiaires : chaque partition seule, recopiée ensuite dans $(IMG)
BOOT_PART = $(BUILD)/usbkey/partition-boot.tmp
ROOT_PART = $(BUILD)/usbkey/partition-root.tmp

# Dossiers compris : l'image est refaite dès qu'un fichier est modifié, ajouté ou
# retiré
CONTENT := $(shell find $(ESP) $(ROOTFS))

all: $(IMG)
	$(NOTHING)

RIGHTS = $(ROOT)/rootfs/rights.conf

$(IMG): $(CONTENT) $(RIGHTS) fill_fat32.py set_rights.py makefile ../common.mk
	@mkdir -p $(BUILD)/usbkey
	$(call say,IMG,$@)
	$(Q)truncate -s 0 $(BOOT_PART)
	$(Q)truncate -s 64M $(BOOT_PART)
	$(Q)mkfs.fat -F 32 -s 1 -h 2048 -n DENYX-BOOT $(BOOT_PART) >/dev/null
	$(Q)python3 fill_fat32.py $(BOOT_PART) $(ESP)
	$(Q)truncate -s 0 $(ROOT_PART)
	$(Q)truncate -s 64M $(ROOT_PART)
	$(Q)mkfs.ext2 -q -b 4096 -m 0 -O ^dir_index,^resize_inode -L DENYX-ROOT \
	    -d $(ROOTFS) $(ROOT_PART)
	$(Q)python3 set_rights.py $(ROOT_PART) $(ROOTFS) $(RIGHTS)
	$(Q)truncate -s 0 $@
	$(Q)truncate -s 130M $@
	$(Q)printf 'label: gpt\nstart=2048, size=131072, type=U, name=DENYX-BOOT\nstart=133120, size=131072, type=L, name=DENYX-ROOT\n' | sfdisk -q $@
	$(Q)dd if=$(BOOT_PART) of=$@ bs=1M seek=1 conv=notrunc,sparse status=none
	$(Q)dd if=$(ROOT_PART) of=$@ bs=1M seek=65 conv=notrunc,sparse status=none

.PHONY: all
