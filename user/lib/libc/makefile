# user/lib/libc : la bibliothèque C de denyx
#
#   include/   ses en-têtes : ce que les programmes ont le droit d'appeler
#   src/       son code
#   crt0.asm   le début de chaque programme
#
# Le résultat est dans build/user/lib/libc/. C'est tout ce dont un programme a besoin, sans
# voir les sources :
#   include/      les en-têtes, avec ceux qui sont communs avec le noyau
#   lib/libc.a    le code compilé : une archive de fichiers .o. « ar t » en donne la
#                 liste, et « nm » les fonctions
#   lib/crt0.o
include ../../../common.mk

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
OBJ = $(patsubst src/%,$(LIBC)/obj/%.o,$(basename $(wildcard src/*.c src/*.asm))) $(MUSL_OBJ)

# math.h et fenv.h : le code de musl 1.2.5, tel quel (voir musl/LISEZMOI.md). Comme dans
# musl, un fichier de x86_64/ remplace celui du même nom au-dessus : sqrt avec
# l'instruction sqrtsd, les long double avec les instructions x87. Les .o vont tous dans
# obj/, sans sous-dossier : la brique tcc les retrouve par leur nom (« ar t »).
MUSL_DIRS = musl/src/math musl/src/fenv
MUSL_ARCH = $(wildcard $(MUSL_DIRS:%=%/x86_64/*.c) $(MUSL_DIRS:%=%/x86_64/*.s))
MUSL_SRC  = $(MUSL_ARCH) $(foreach f,$(wildcard $(MUSL_DIRS:%=%/*.c)),\
                $(if $(filter $(basename $(notdir $f)),$(basename $(notdir $(MUSL_ARCH)))),,$f))
MUSL_OBJ  = $(addprefix $(LIBC)/obj/,$(addsuffix .o,$(basename $(notdir $(MUSL_SRC)))))

# Les options de musl : -frounding-math (le sens de l'arrondi peut changer en cours de
# route), -fexcess-precision=standard. -w : pas d'avertissements, ce n'est pas notre code.
# musl/denyx/ donne les quelques mots que musl prend dans ses propres en-têtes, comme
# « hidden » : -include les ajoute en tête de chaque fichier.
MUSL_CFLAGS = $(filter-out -std=c11 -Wall -Wextra,$(CFLAGS)) -std=c99 -w -frounding-math \
              -fexcess-precision=standard -fno-strict-aliasing -Imusl/denyx -include features.h \
              -Imusl/src/internal -Imusl/arch/generic

all: $(LIBC)/lib/libc.a $(LIBC)/lib/libm.a $(LIBC)/lib/crt0.o $(HEADERS)
	$(NOTHING)

$(LIBC)/include/%.h: include/%.h
	@mkdir -p $(@D)
	$(Q)cp $< $@

$(LIBC)/include/denyx/%.h: $(ROOT)/common/%.h
	@mkdir -p $(@D)
	$(Q)cp $< $@

# « | $(HEADERS) » : les copier d'abord, sans tout recompiler si l'un d'eux change.
# Les fichiers .d disent déjà qui utilise quoi.
$(LIBC)/obj/%.o: src/%.c makefile ../../../common.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(CFLAGS) -c -o $@ $<

# float_format.c est le code de musl : pas d'avertissements, comme pour le dossier musl/
$(LIBC)/obj/float_format.o: CFLAGS += -w

$(LIBC)/obj/%.o: src/%.asm makefile ../../../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)nasm -f elf64 -o $@ $<

$(LIBC)/obj/%.o: musl/src/math/x86_64/%.c makefile ../../../common.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(MUSL_CFLAGS) -c -o $@ $<

$(LIBC)/obj/%.o: musl/src/math/x86_64/%.s makefile ../../../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)gcc -c -o $@ $<

$(LIBC)/obj/%.o: musl/src/fenv/x86_64/%.s makefile ../../../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)gcc -c -o $@ $<

$(LIBC)/obj/%.o: musl/src/math/%.c makefile ../../../common.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(MUSL_CFLAGS) -c -o $@ $<

$(LIBC)/obj/%.o: musl/src/fenv/%.c makefile ../../../common.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(MUSL_CFLAGS) -c -o $@ $<

$(LIBC)/lib/crt0.o: crt0.asm makefile ../../../common.mk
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

# libm.a, vide : les fonctions de math.h sont dans libc.a, comme chez musl. Elle est là
# pour les programmes dont le makefile demande -lm.
$(LIBC)/lib/libm.a: makefile
	@mkdir -p $(@D)
	$(call say,AR,$@)
	$(Q)rm -f $@
	$(Q)ar rcs $@

-include $(OBJ:.o=.d)

.PHONY: all
