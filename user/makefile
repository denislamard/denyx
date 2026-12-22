# user : les programmes, posés dans /bin par la brique rootfs
#
# Un fichier par programme : bin/ls.c devient /bin/ls. Un plus gros a un dossier, dont
# tous les fichiers sont liés ensemble : bin/sh/*.c devient /bin/sh. Ils ne connaissent de la
# bibliothèque C que ce que la brique libc a fabriqué : ses en-têtes, libc.a et
# crt0.o.
include ../common.mk

# Les programmes ont droit aux registres SSE, contrairement au noyau : celui-ci
# les garde et les rend à chaque changement de programme.
# -ffreestanding -nostdlib : notre bibliothèque au lieu de celle d'Ubuntu
# Les autres options sont expliquées dans kernel/makefile.
# -nostdinc -isystem ... : les en-têtes de notre libc, pas ceux d'Ubuntu (gcc garde
# les siens : stdarg.h, stddef.h, stdint.h, stdbool.h)
# -isystem lib/stb : stb_image.h, pour lire les images (voir lib/stb/LISEZMOI.md)
CFLAGS = -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector \
         -fno-pie -fcf-protection=none -fno-asynchronous-unwind-tables \
         -nostdinc -isystem $(shell gcc -print-file-name=include) -I$(LIBC)/include \
         -I$(SSL)/include -isystem lib/stb -MMD -MP
SSL = $(BUILD)/user/lib/ssl

# -z separate-code : le code seul dans ses pages, qui ne sont jamais modifiables
# --gc-sections : laisser de côté les fonctions inutilisées de la bibliothèque
# -s : sans les informations de débogage, qui restent dans les .o
LDFLAGS = -nostdlib -static -z max-page-size=4096 -z separate-code -z noexecstack \
          --gc-sections --build-id=none -s

FOLDERS  := $(patsubst bin/%/,%,$(sort $(dir $(wildcard bin/*/*.c))))
PROGRAMS := $(sort $(patsubst bin/%.c,%,$(wildcard bin/*.c)) $(FOLDERS))
OUT = $(BUILD)/user/programs

all: $(PROGRAMS:%=$(OUT)/%)
	$(NOTHING)

# Les .o d'un programme : le sien, ou ceux de son dossier
objects = $(patsubst bin/%.c,$(BUILD)/user/bin/%.o,$(or $(wildcard bin/$(1)/*.c),bin/$(1).c))

# Un programme en dossier peut avoir ses propres en-têtes, trouvés par ""
$(BUILD)/user/bin/%.o: bin/%.c makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(CFLAGS) -c -o $@ $<

# -L dossier -lc : chercher « libc.a » dans ce dossier. Elle vient après le .o du
# programme, car ld n'y prend que ce qui manque à ce qu'il a déjà lu. Pour la même
# raison, libbearssl.a (https) vient avant libc.a, dont elle se sert. Un programme
# qui n'appelle pas BearSSL n'en reçoit rien.
# Le « $$ » retarde le calcul : il faut d'abord savoir quel est le programme
.SECONDEXPANSION:
$(OUT)/%: $$(call objects,%) $(LIBC)/lib/crt0.o $(LIBC)/lib/libc.a $(SSL)/libbearssl.a
	@mkdir -p $(@D)
	$(call say,LD,$@)
	$(Q)ld $(LDFLAGS) -o $@ $(LIBC)/lib/crt0.o $(call objects,$*) -L$(SSL) -lbearssl \
	    -L$(LIBC)/lib -lc

-include $(wildcard $(BUILD)/user/bin/*.d $(BUILD)/user/bin/*/*.d)

# Garder les .o des programmes, que make prendrait pour des fichiers provisoires
.SECONDARY:
.PHONY: all
