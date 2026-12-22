# sdk : de quoi compiler sur ce PC, avec clang, des programmes pour denyx
#
#   denyx-cc   le compilateur : appelle clang avec les options qu'il faut pour denyx
#   denyx-ar   fabrique une bibliothèque .a
#   example/   un petit projet avec son makefile, à recopier pour commencer le sien
#
# « SDK » (software development kit) est le nom habituel de ce genre de trousse : tout
# ce qu'il faut pour écrire des programmes pour un système, sans avoir ses sources.
#
# Cette brique ne compile rien : elle rassemble dans build/sdk/ ce que d'autres ont
# fabriqué.
#
#   bin/denyx-cc, denyx-ar     les deux commandes
#   sysroot/usr/include/       les en-têtes de la libc (stdio.h...), et ceux de BearSSL
#   sysroot/usr/lib/libc.a     la libc, où l'éditeur de liens prend les fonctions appelées
#   sysroot/usr/lib/libm.a     vide : math.h est dans libc.a, mais « -lm » doit marcher
#   sysroot/usr/lib/crt0.o     le début de chaque programme
#   sysroot/usr/lib/libbearssl.a   le chiffrement de https, pour qui écrit -lbearssl
#   example/                   le petit projet
#
# « sysroot » (system root) : un dossier du PC rangé comme la racine « / » de denyx. Le
# compilateur y cherche les en-têtes et les bibliothèques, au lieu de ceux d'Ubuntu.
# C'est le même rangement que /usr/include et /usr/lib dans denyx, où tcc les trouve.
#
# Contrairement à tcc, la libc est ici celle des programmes de /bin, telle quelle :
# l'éditeur de liens ld sait y laisser de côté les fonctions inutilisées.
#
# Pour s'en servir depuis n'importe quel dossier, ajouter build/sdk/bin au PATH (la
# liste des dossiers où le shell cherche les commandes), dans ~/.bashrc :
#     export PATH="$HOME/dev_perso/os-fi/build/sdk/bin:$PATH"
# Puis, n'importe où :
#     denyx-cc hello.c -o hello
#
# « make clean » efface build/sdk/ avec le reste, et « make » ou « make sdk » le refait.
include ../common.mk

SDK     = $(BUILD)/sdk
SYSROOT = $(SDK)/sysroot
DONE    = $(BUILD)/sdk.done
SSL     = $(BUILD)/user/lib/ssl

# Tout ce qui est recopié. Dossiers compris : un fichier retiré change la date du sien.
CONTENT := $(shell find $(LIBC)/include $(SSL)/include example) denyx-cc denyx-ar \
           $(LIBC)/lib/libc.a $(LIBC)/lib/libm.a $(LIBC)/lib/crt0.o $(SSL)/libbearssl.a

all: $(DONE)
	$(NOTHING)

# Comme la brique rootfs : on repart d'un dossier vide, pour ne pas garder un fichier
# retiré du projet.
# install -m 755 : copier en donnant le droit d'exécuter, que les scripts n'ont pas
# dans le dépôt
$(DONE): $(CONTENT) makefile ../common.mk
	$(call say,SDK,$(SDK))
	$(Q)rm -rf $(SDK)
	$(Q)mkdir -p $(SDK)/bin $(SYSROOT)/usr/lib
	$(Q)install -m 755 denyx-cc denyx-ar $(SDK)/bin/
	$(Q)cp -r $(LIBC)/include $(SYSROOT)/usr/include
	$(Q)cp $(SSL)/include/*.h $(SYSROOT)/usr/include/
	$(Q)cp $(LIBC)/lib/libc.a $(LIBC)/lib/libm.a $(LIBC)/lib/crt0.o $(SSL)/libbearssl.a \
	    $(SYSROOT)/usr/lib/
	$(Q)cp -r example $(SDK)/example
	$(Q)touch $@

.PHONY: all
