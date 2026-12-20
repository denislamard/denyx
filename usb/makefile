# usb : l'image disque pour un vrai PC, fabriquée à partir de $(ESP)
#
# os-fi.img contient une table de partitions GPT et une partition EFI :
#   secteur 0       « MBR protecteur », pour les vieux outils
#   secteur 1...    GPT : la liste des partitions (avec une copie à la fin)
#   secteur 2048    partition EFI de 64 Mo en FAT32 (2048 = 1 Mo, alignement)
# type=U : « EFI System Partition », le type que le firmware recherche.
# mkfs.fat -s 1 : clusters de 512 octets, car FAT32 en exige au moins 65525.
# Tout se passe dans des fichiers : ni root, ni disque réel.
include ../common.mk

# Fichier intermédiaire : la partition FAT32 seule. La dernière commande (dd) la
# recopie dans $(IMG), et c'est $(IMG) que make usb écrit sur la clé.
PARTITION = $(BUILD)/usb/partition-fat32.tmp

# Tout ce que les briques ont posé dans $(ESP), dossiers compris : l'image est
# refaite dès qu'un fichier y est modifié, ajouté ou retiré.
CONTENT := $(shell find $(ESP))

all: $(IMG)
	$(NOTHING)

$(IMG): $(CONTENT) fill_fat32.py makefile ../common.mk
	@mkdir -p $(dir $(PARTITION))
	$(call say,IMG,$@)
	$(Q)truncate -s 0 $(PARTITION)
	$(Q)truncate -s 64M $(PARTITION)
	$(Q)mkfs.fat -F 32 -s 1 -h 2048 -n OSFI $(PARTITION) >/dev/null
	$(Q)python3 fill_fat32.py $(PARTITION) $(ESP)
	$(Q)truncate -s 0 $@
	$(Q)truncate -s 66M $@
	$(Q)printf 'label: gpt\nstart=2048, size=131072, type=U, name=ESP\n' | sfdisk -q $@
	$(Q)dd if=$(PARTITION) of=$@ bs=1M seek=1 conv=notrunc,sparse status=none

.PHONY: all
