# qemu : démarrer os-fi dans une machine virtuelle, à l'écran ou en test
include ../common.mk

# Le firmware tient en deux fichiers : son code (lecture seule) et ses
# variables (ordre de démarrage...), dont on prend une copie modifiable.
OVMF_CODE = /usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS = /usr/share/OVMF/OVMF_VARS_4M.fd

# Mémoire de la machine (make test RAM=6G pour la changer)
RAM = 256M

# Nombre de processeurs (make run CPUS=8 pour le changer)
CPUS = 4

# Résolution de l'écran virtuel (make run RES=1920x1080 pour la changer).
# xres et yres règlent l'écran que QEMU imite : il annonce au firmware cette
# taille comme étant la sienne, OVMF la choisit, et le chargeur la reprend. Il
# n'y a donc rien à changer dans os-fi, et un vrai PC garde son propre réglage.
# Essayé jusqu'à 2560x1600. En 3840x2160, OVMF ignore la demande (1280x800).
# vgamem_mb : la mémoire vidéo, 4 octets par pixel (16 Mo par défaut).
RES    = 1280x800
RES_WH = $(subst x, ,$(RES))
SCREEN = -vga none -device VGA,xres=$(word 1,$(RES_WH)),yres=$(word 2,$(RES_WH)),vgamem_mb=64

# Autres options de la machine (make run MACHINE=,i8042=off : sans clavier PS/2)
MACHINE =

# Matériel USB en plus (make run USB="-device qemu-xhci -device usb-kbd")
USB =

# Faire planter le noyau exprès (make run CRASH=pf), voir init/crash_test.c
CRASH =
CRASH_OPTION = $(if $(CRASH),-fw_cfg name=opt/osfi/crash$(comma)string=$(CRASH)) \
               $(if $(MEMTEST),-fw_cfg name=opt/osfi/memtest$(comma)string=1) \
               $(if $(SMPTEST),-fw_cfg name=opt/osfi/smptest$(comma)string=1) \
               $(if $(SCHEDTEST),-fw_cfg name=opt/osfi/schedtest$(comma)string=1)
comma = ,

QEMU = qemu-system-x86_64 -machine q35$(MACHINE) -m $(RAM) -smp $(CPUS) -net none $(SCREEN) $(USB) $(CRASH_OPTION) \
       -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE)

# Par défaut, fat:rw:rép : QEMU présente le dossier comme un disque FAT, sans
# avoir à fabriquer d'image.
DISK_PATH = $(ESP)
DISK = -drive format=raw,file=fat:rw:$(DISK_PATH)

# Pour les cibles *-image : l'image, branchée comme une clé USB (contrôleur
# xHCI + stockage USB), pour suivre le même chemin que sur un vrai PC.
run-image test-image: DISK_PATH = $(IMG)
run-image test-image: DISK = -drive if=none,id=stick,format=raw,file=$(DISK_PATH) \
                             -device qemu-xhci -device usb-storage,drive=stick

# Le texte que les tests attendent (envoyé par kernel/init/main.c, donc la
# preuve que tout le chemin marche, du firmware au noyau)
MESSAGE = KERNEL STARTED

# Durée maximale d'un test, en secondes (make test TIMEOUT=3 pour la changer)
TIMEOUT = 20

run run-image:
	@mkdir -p $(BUILD)/qemu
	$(call say,QEMU,$(DISK_PATH))
	$(Q)cp $(OVMF_VARS) $(BUILD)/qemu/vars.fd
	$(Q)$(QEMU) -drive if=pflash,format=raw,file=$(BUILD)/qemu/vars.fd \
	    $(DISK) -serial stdio

# OVMF recopie la console sur le port série, et le noyau y écrit aussi : on
# l'enregistre dans un fichier et on y cherche notre message. Le noyau ne rend
# pas la main : on arrête QEMU dès que le message est là, ou au bout de TIMEOUT
# secondes. Chaque essai a son propre dossier, donc deux tests peuvent tourner
# en même temps. Les messages de QEMU lui-même (qemu.log) ne sont montrés que
# si le test échoue.
define run_test
@mkdir -p $(BUILD)/qemu
@run_dir=$$(mktemp -d $(BUILD)/qemu/$@.XXXXXX) || exit 1; \
log=$$run_dir/serial.log; : > $$log; \
cp $(OVMF_VARS) $$run_dir/vars.fd || exit 1; \
$(QEMU) -drive if=pflash,format=raw,file=$$run_dir/vars.fd \
    $(DISK) -display none -serial file:$$log \
    $(if $(KEYS),-monitor unix:$$run_dir/monitor$(comma)server=on$(comma)wait=off) \
    2>$$run_dir/qemu.log & pid=$$!; \
$(if $(KEYS),python3 type_keys.py $$run_dir/monitor $$log $(KEYS) &) \
ok=no; i=0; \
while [ $$i -lt $$(($(TIMEOUT) * 5)) ] && kill -0 $$pid 2>/dev/null; do \
    if grep -a -q "$(MESSAGE)" $$log; then ok=yes; break; fi; \
    sleep 0.2; i=$$((i + 1)); \
done; \
kill $$pid 2>/dev/null; wait $$pid 2>/dev/null; \
if [ $$ok = yes ]; then echo "TEST OK ($@)"; \
else cat $$run_dir/qemu.log; echo "TEST FAILED ($@, see $$log)"; exit 1; fi
endef

test test-image:
	$(run_test)

# Le noyau remplit et vérifie toute sa mémoire, plusieurs fois. On lui en donne
# peu, car le PC doit vraiment la fournir (make test-memory RAM=6G pour plus).
test-memory: RAM = 512M
test-memory: MEMTEST = 1
test-memory: MESSAGE = memory test passed
test-memory:
	$(run_test)

# Huit processeurs affichent, comptent et demandent de la mémoire ensemble
test-smp: CPUS = 8
test-smp: SMPTEST = 1
test-smp: MESSAGE = smp test passed
test-smp:
	$(run_test)

# Des threads se partagent 4 processeurs, dorment, s'attendent et se terminent
test-sched: CPUS = 4
test-sched: SCHEDTEST = 1
test-sched: MESSAGE = scheduler test passed
test-sched:
	$(run_test)

# Tape au clavier (français) : echo Été à Noël : 5€ [ok], avec une faute de
# frappe corrigée. Les touches portent leur nom américain, voir type_keys.py.
SENTENCE = e c h o spc caps_lock 2 caps_lock t 2 spc 0 spc shift-n o \
           shift-bracket_left e l spc dot spc shift-5 alt_r-e spc \
           alt_r-5 o x backspace k alt_r-minus ret
test-keyboard test-usb-keyboard: KEYS = $(SENTENCE)
test-keyboard test-usb-keyboard: MESSAGE = ^Été à Noël : 5€ \[ok\]
test-keyboard:
	$(run_test)

# La même phrase sur un clavier USB, derrière un hub, dans un PC sans PS/2
test-usb-keyboard: MACHINE = ,i8042=off
test-usb-keyboard: USB = -device qemu-xhci,id=usb -device usb-hub,bus=usb.0,port=1 \
                         -device usb-kbd,bus=usb.0,port=1.3
test-usb-keyboard:
	$(run_test)

# Brancher un clavier USB après le démarrage, le débrancher au milieu d'un mot,
# en brancher un autre et finir la phrase
test-usb-hotplug: MACHINE = ,i8042=off
test-usb-hotplug: USB = -device qemu-xhci,id=usb
test-usb-hotplug: KEYS = @device_add/usb-kbd,bus=usb.0,id=a e c h o spc p l \
                         @device_del/a @device_add/usb-kbd,bus=usb.0,id=b u g ret
test-usb-hotplug: MESSAGE = ^plug
test-usb-hotplug:
	$(run_test)

# Sans contrôleur PS/2, le noyau doit le dire et continuer
test-no-keyboard: MACHINE = ,i8042=off
test-no-keyboard: MESSAGE = no PS/2 controller found
test-no-keyboard:
	$(run_test)

# Les plantages provoqués : chacun doit afficher le bon rapport, au lieu de
# redémarrer la machine.
CRASHES    = pf ro nx gp de ud df null so ap
REPORT_pf  = write at 0x00007ead00000000: page not mapped
REPORT_ro  = write at 0xffffffff8.*: forbidden by the page rights
REPORT_nx  = execute at 0xffffffff8.*: forbidden by the page rights
REPORT_null = write at 0x0000000000000000: page not mapped
REPORT_ap  = EXCEPTION 8: \#DF double fault (processor 1
REPORT_so  = kernel stack overflow at 0xffffff0000000
REPORT_gp  = EXCEPTION 13: \#GP
REPORT_de  = EXCEPTION 0: \#DE
REPORT_ud  = EXCEPTION 6: \#UD
REPORT_df  = EXCEPTION 8: \#DF
CRASH_TESTS = $(CRASHES:%=test-crash-%)

test-crash: $(CRASH_TESTS)

$(CRASH_TESTS): CRASH = $(@:test-crash-%=%)
test-crash-ap: CPUS = 4
$(CRASH_TESTS): MESSAGE = $(REPORT_$(CRASH))
$(CRASH_TESTS):
	$(run_test)

.PHONY: run run-image test test-image test-memory test-smp test-sched test-keyboard \
        test-usb-keyboard test-usb-hotplug test-no-keyboard test-crash $(CRASH_TESTS)
