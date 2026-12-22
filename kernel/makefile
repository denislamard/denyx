# kernel : le noyau, posé en \DENYX\KERNEL.ELF
#
#   init/          l'entrée du noyau
#   arch/x86_64/   ce qui dépend du processeur : GDT, interruptions, APIC, timer
#   acpi/          les tables qui décrivent le matériel
#   console/       du texte à l'écran
#   drivers/       les périphériques
#   lib/           outils utilisés partout
include ../common.mk

CC = gcc
LD = ld
AS = nasm

# Contrairement au chargeur, le noyau est un ELF : le gcc d'Ubuntu suffit.
# -mcmodel=kernel       : le code est dans les 2 derniers Go d'adresses
# -fno-pie              : adresse fixe, choisie dans kernel.ld
# -mno-red-zone         : une interruption écrira juste sous la pile
# -mgeneral-regs-only   : le noyau ne touche pas aux registres SSE, qui
#                         gardent les calculs du programme interrompu
# -fcf-protection=none, -fno-asynchronous-unwind-tables : pas de code ni de
#                         tables en plus, dont on ne se sert pas
# -g                    : pour retrouver une ligne à partir d'une adresse. Le
#                         chargeur ignore ces informations
# -I.                   : les .h s'écrivent avec leur dossier, "lib/kprintf.h"
# -MMD -MP              : suivre les .h utilisés, comme dans boot/makefile
CFLAGS = -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector \
         -mcmodel=kernel -fno-pie -mno-red-zone -mgeneral-regs-only \
         -fcf-protection=none -fno-asynchronous-unwind-tables \
         -I. -I$(ROOT)/common -MMD -MP

# -z max-page-size=4096 : segments alignés sur 4 Ko (le chargeur y tient)
LD_SCRIPT  = arch/x86_64/kernel.ld
LDFLAGS = -T $(LD_SCRIPT) -nostdlib -z max-page-size=4096 -z noexecstack

# Tous les .c et .asm des sous-dossiers : rien à changer ici pour en ajouter un. Les
# objets suivent la même arborescence dans build/kernel/.
SRC := $(sort $(shell find . -name '*.c' -printf '%P\n'))
ASM := $(sort $(shell find . -name '*.asm' -printf '%P\n'))
OBJ = $(SRC:%.c=$(BUILD)/kernel/%.o) $(ASM:%.asm=$(BUILD)/kernel/%.o)
ELF = $(ESP)/DENYX/KERNEL.ELF

all: $(ELF)
	$(NOTHING)

$(BUILD)/kernel/%.o: %.c makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/kernel/%.o: %.asm makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)$(AS) -f elf64 -g -F dwarf -o $@ $<

# Le compilateur ne voit pas les .incbin : on déclare les polices à la main
$(BUILD)/kernel/console/font.o: console/terminus16.psf console/terminus16-bold.psf

$(ELF): $(OBJ) $(LD_SCRIPT)
	@mkdir -p $(@D)
	$(call say,LD,$@)
	$(Q)$(LD) $(LDFLAGS) -o $@ $(OBJ)

-include $(OBJ:.o=.d)

.PHONY: all
