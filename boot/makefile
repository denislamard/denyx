# boot : le chargeur UEFI, posé en \EFI\BOOT\BOOTX64.EFI
include ../common.mk

# Un .EFI est un exécutable PE32+ (le format de Windows), pas un ELF. clang
# sait compiler pour cette cible, et le ld de binutils sait la relier.
CC  = clang-18
LD  = ld

# -target ...windows : convention d'appel Microsoft, celle qu'UEFI impose
# -ffreestanding     : pas de bibliothèque C derrière nous
# -fshort-wchar      : caractères larges sur 16 bits, comme CHAR16
# -mno-red-zone      : une interruption du firmware peut écrire sous la pile
# -MMD               : noter dans un .d les .h utilisés par chaque .c
# -MP                : ne pas bloquer si un de ces .h est renommé ou supprimé
CFLAGS = -target x86_64-unknown-windows -std=c11 -O2 -Wall -Wextra \
         -ffreestanding -fshort-wchar -mno-red-zone -fno-stack-protector \
         -I$(ROOT)/common -MMD -MP

# -m i386pep             : produire du PE32+
# --subsystem 10         : 10 = « application EFI »
# --enable-reloc-section : le firmware choisit l'adresse de chargement, il lui
#                          faut la liste des adresses à corriger (.reloc)
LDFLAGS = -m i386pep --subsystem 10 -e efi_main --image-base 0 \
          --dynamicbase --enable-reloc-section

SRC = $(wildcard *.c)
OBJ = $(SRC:%.c=$(BUILD)/boot/%.o)
EFI = $(ESP)/EFI/BOOT/BOOTX64.EFI

all: $(EFI)
	$(NOTHING)

$(BUILD)/boot/%.o: %.c makefile ../common.mk
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)$(CC) $(CFLAGS) -c -o $@ $<

$(EFI): $(OBJ)
	@mkdir -p $(@D)
	$(call say,EFI,$@)
	$(Q)$(LD) $(LDFLAGS) -o $@ $^

# Les .d écrits par -MMD : un .h modifié recompile les .c qui l'incluent
-include $(OBJ:.o=.d)

.PHONY: all
