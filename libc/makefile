# libc : la bibliothèque C de denyx
#
#   include/   ses en-têtes : ce que les programmes ont le droit d'appeler
#   src/       son code
#   crt0.asm   le début de chaque programme
#
# Le résultat est dans build/libc/. C'est tout ce dont un programme a besoin, sans
# voir les sources :
#   include/      les en-têtes, avec ceux qui sont communs avec le noyau
#   lib/libc.a    le code compilé : une archive de fichiers .o. « ar t » en donne la
#                 liste, et « nm » les fonctions
#   lib/crt0.o
include ../common.mk

# -ffreestanding : ne pas supposer que la bibliothèque d'Ubuntu est là
# -ffunction-sections, -fdata-sections : chaque fonction dans son morceau, pour que
#         l'éditeur de liens laisse de côté celles dont un programme ne se sert pas
# Les autres options sont expliquées dans kernel/makefile.
# -nostdinc -isystem ... : nos en-têtes à la place de ceux d'Ubuntu, sauf ceux que gcc
#         fournit lui-même (stdarg.h, stddef.h, stdint.h, stdbool.h)
CFLAGS = -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector \
         -fno-pie -fcf-protection=none -fno-asynchronous-unwind-tables \
         -ffunction-sections -fdata-sections \
         -nostdinc -isystem $(GCC_INCLUDE) -I$(LIBC)/include -MMD -MP
GCC_INCLUDE := $(shell gcc -print-file-name=include)

# Les en-têtes, avec leurs sous-dossiers (sys/, netinet/, arpa/, denyx/). Ceux de
# common/, partagés avec le noyau, vont dans denyx/ : #include <denyx/syscall.h>.
SHARED  = error_codes.h syscall.h version.h
HEADERS = $(patsubst include/%,$(LIBC)/include/%,$(wildcard include/*.h include/*/*.h)) \
          $(SHARED:%=$(LIBC)/include/denyx/%)
OBJ = $(patsubst src/%,$(LIBC)/obj/%.o,$(basename $(wildcard src/*.c src/*.asm)))

all: $(LIBC)/lib/libc.a $(LIBC)/lib/crt0.o $(HEADERS)
	$(NOTHING)

$(LIBC)/include/%.h: include/%.h
	@mkdir -p $(@D)
	$(Q)cp $< $@

$(LIBC)/include/denyx/%.h: $(ROOT)/common/%.h
	@mkdir -p $(@D)
	$(Q)cp $< $@

# « | $(HEADERS) » : les copier d'abord, sans tout recompiler si l'un d'eux change.
# Les fichiers .d disent déjà qui utilise quoi.
$(LIBC)/obj/%.o: src/%.c makefile ../common.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(CFLAGS) -c -o $@ $<

$(LIBC)/obj/%.o: src/%.asm makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)nasm -f elf64 -o $@ $<

$(LIBC)/lib/crt0.o: crt0.asm makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)nasm -f elf64 -o $@ $<

# ar ajoute à une archive qui existe : on l'efface d'abord, pour ne pas garder un
# fichier retiré. « src » est là parce que sa date change dans ce cas.
$(LIBC)/lib/libc.a: $(OBJ) src
	@mkdir -p $(@D)
	$(call say,AR,$@)
	$(Q)rm -f $@
	$(Q)ar rcs $@ $(OBJ)

-include $(OBJ:.o=.d)

.PHONY: all
