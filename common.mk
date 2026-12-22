# common.mk : ce que toutes les briques partagent (inclus par chaque makefile)

# Le dossier du projet, calculé depuis l'emplacement de ce fichier : les
# chemins sont justes quel que soit le dossier d'où make est lancé.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

BUILD := $(ROOT)/build
ESP   := $(BUILD)/esp
IMG   := $(BUILD)/denyx.img
# Les deux partitions de l'image : ESP pour démarrer, ROOTFS pour le système
ROOTFS := $(BUILD)/rootfs
# La bibliothèque C compilée, avec ses en-têtes
LIBC   := $(BUILD)/user/lib/libc

# L'affichage : une ligne courte par fichier (« CC  kernel/init/main.c ») au lieu
# de la commande entière. make V=1 montre aussi les commandes complètes.
#
# Normalement, make écrit chaque commande avant de la lancer. Un @ placé devant
# la rend muette. $(Q) vaut @ d'habitude, et rien du tout avec V=1 : il suffit
# de le mettre devant les commandes pour choisir de les voir ou non.
# Les erreurs et les avertissements des outils s'affichent dans tous les cas.
V = 0
Q = $(if $(filter 1,$(V)),,@)

# $(call say,CC,fichier) affiche la ligne courte. $(1) et $(2) sont les deux
# arguments ; abspath puis patsubst donnent le chemin depuis la racine du projet.
say = @printf '  %-5s %s\n' '$(1)' '$(patsubst $(ROOT)/%,%,$(abspath $(2)))'

# « : » est une commande qui ne fait rien. Sans aucune commande à lancer, make
# écrirait « Rien à faire pour all » pour chaque brique déjà à jour.
NOTHING = @:

# Ne pas annoncer « on entre dans le répertoire... » à chaque brique
MAKEFLAGS += --no-print-directory

# Si une commande échoue, make efface le fichier à moitié écrit
.DELETE_ON_ERROR:
