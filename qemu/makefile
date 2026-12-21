# qemu : démarrer denyx dans une machine virtuelle, à l'écran ou en test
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
# n'y a donc rien à changer dans denyx, et un vrai PC garde son propre réglage.
# Essayé jusqu'à 2560x1600. En 3840x2160, OVMF ignore la demande (1280x800).
# vgamem_mb : la mémoire vidéo, 4 octets par pixel (16 Mo par défaut).
# RES    = 1280x800
RES    = 1920x1080
RES_WH = $(subst x, ,$(RES))
SCREEN = -vga none -device VGA,xres=$(word 1,$(RES_WH)),yres=$(word 2,$(RES_WH)),vgamem_mb=64

# Autres options de la machine (make run MACHINE=,i8042=off : sans clavier PS/2)
MACHINE =

# Matériel USB en plus (make run USB="-device qemu-xhci -device usb-kbd")
USB =

# Entrer sans mot de passe (make run LOGIN=root). Les tests le font au nom de root.
LOGIN = root
run: LOGIN =

# Faire planter le noyau exprès (make run CRASH=pf), voir init/crash_test.c
CRASH =
CRASH_OPTION = $(if $(CRASH),-fw_cfg name=opt/denyx/crash$(comma)string=$(CRASH)) \
               $(if $(MEMTEST),-fw_cfg name=opt/denyx/memtest$(comma)string=1) \
               $(if $(SMPTEST),-fw_cfg name=opt/denyx/smptest$(comma)string=1) \
               $(if $(FILETEST),-fw_cfg name=opt/denyx/filetest$(comma)string=$(FILETEST)) \
               $(if $(PROGRAM),-fw_cfg name=opt/denyx/program$(comma)string=$(PROGRAM)) \
               $(if $(LOGIN),-fw_cfg name=opt/denyx/login$(comma)string=$(LOGIN)) \
               $(if $(SCHEDTEST),-fw_cfg name=opt/denyx/schedtest$(comma)string=1)
comma = ,

# La carte réseau : une Intel 82576 (pilote igb), reliée au « réseau utilisateur » de
# QEMU. denyx y reçoit 10.0.2.15 par DHCP ; 10.0.2.2 est ce PC, 10.0.2.3 son DNS.
NETWORK = -netdev user,id=n0 -device igb,netdev=n0

QEMU = qemu-system-x86_64 -machine q35$(MACHINE) $(CPU) -m $(RAM) -smp $(CPUS) $(NETWORK) $(SCREEN) $(USB) $(CRASH_OPTION) \
       -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE)

# L'image, branchée comme une clé USB (contrôleur xHCI + stockage USB), pour suivre
# le même chemin que sur un vrai PC. Les tests ne la modifient pas (snapshot=on) et
# peuvent s'en servir en même temps (locking=off).
DISK_PATH = $(IMG)
DISK = -drive if=none,id=stick,format=raw,file=$(DISK_PATH),snapshot=on,file.locking=off \
       -device qemu-xhci,id=boot -device usb-storage,bus=boot.0,drive=stick

# Le texte que les tests attendent (envoyé par kernel/init/main.c, donc la
# preuve que tout le chemin marche, du firmware au noyau)
MESSAGE = KERNEL STARTED

# Ce qui doit être affiché avant de taper les touches d'un test (KEYS)
WAIT_FOR = @denyx

# Durée maximale d'un test, en secondes (make test TIMEOUT=3 pour la changer)
TIMEOUT = 20

# make run utilise une copie de l'image : ce qu'on écrit dans denyx y reste d'une
# fois sur l'autre, jusqu'à ce que make fabrique une nouvelle image. L'original,
# lui, reste neuf pour make usb.
RUN_DISK = $(BUILD)/qemu/run.img
run: DISK_PATH = $(RUN_DISK)
run: DISK = -drive if=none,id=stick,format=raw,file=$(DISK_PATH) \
            -device qemu-xhci,id=boot -device usb-storage,bus=boot.0,drive=stick
run: $(RUN_DISK)
	$(call say,QEMU,$(DISK_PATH))
	$(Q)cp $(OVMF_VARS) $(BUILD)/qemu/vars.fd
	$(Q)$(QEMU) -drive if=pflash,format=raw,file=$(BUILD)/qemu/vars.fd \
	    $(DISK) -serial stdio

$(RUN_DISK): $(IMG)
	@mkdir -p $(@D)
	$(Q)cp --sparse=always $< $@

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
$(if $(KEYS),python3 type_keys.py $$run_dir/monitor $$log "$(WAIT_FOR)" $(KEYS) &) \
ok=no; i=0; \
while [ $$i -lt $$(($(TIMEOUT) * 5)) ] && kill -0 $$pid 2>/dev/null; do \
    if grep -a -q "$(MESSAGE)" $$log; then ok=yes; break; fi; \
    if grep -a -q "test FAILED" $$log; then break; fi; \
    sleep 0.2; i=$$((i + 1)); \
done; \
$(if $(STOPS),if ! kill -0 $$pid 2>/dev/null && grep -a -q "Everything is on the disk" $$log; then ok=yes; fi;) \
kill $$pid 2>/dev/null; wait $$pid 2>/dev/null; \
if [ $$ok = yes ]; then echo "TEST OK ($@)"; \
else cat $$run_dir/qemu.log; echo "TEST FAILED ($@, see $$log)"; exit 1; fi
endef

test:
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

# Un programme fait exprès tout ce qui est interdit, et prend toute la mémoire.
# -cpu max : avec SMEP et SMAP, que le processeur imité par défaut n'a pas.
test-user: PROGRAM = /bin/usertest
test-user: CPU = -cpu max
test-user: TIMEOUT = 400
test-user: MESSAGE = user test passed
test-user:
	$(run_test)

# La libc : printf, strtol, qsort, sscanf, FILE, le temps... Le même programme
# compile aussi sous Linux et doit y donner le même résultat (voir libctest.c).
test-libc: PROGRAM = /bin/libctest
test-libc: TIMEOUT = 60
test-libc: MESSAGE = libc test passed
test-libc:
	$(run_test)

# Les commandes du shell, données avec « sh -c » : variables, if, for, alias...
# et les programmes de /bin. En partie sur le disque, que Linux vérifie ensuite.
test-shell-language: PROGRAM = /bin/shelltest
test-shell-language: TIMEOUT = 200
test-shell-language: DISK = $(COPY_DISK)
test-shell-language: MESSAGE = shell test passed
test-shell-language: COPY = $(BUILD)/qemu/$@
test-shell-language:
	$(copy_image)
	$(run_test)
	$(check_copy)

# Éteindre et redémarrer : QEMU doit se terminer de lui-même (-no-reboot)
test-poweroff: KEYS = p o z e r o f f ret
test-reboot: KEYS = r e b o o t ret
test-poweroff test-reboot: CPUS = 4
test-poweroff test-reboot: DISK = $(COPY_DISK) -no-reboot
test-poweroff test-reboot: MESSAGE = this text never appears
test-poweroff test-reboot: COPY = $(BUILD)/qemu/$@
test-poweroff test-reboot: STOPS = 1
test-poweroff test-reboot:
	$(copy_image)
	$(run_test)
	$(check_copy)

# Corriger une ligne : ec, Tab, xbc, gauche deux fois, effacer, a, Fin. Puis la
# reprendre avec la flèche du haut et ajouter d.
test-edit: KEYS = e c tab x b c left left backspace q end ret up d ret
test-edit: MESSAGE = ^abcd
test-edit:
	$(run_test)

# Ctrl+Z suspend wc, qui n'a encore rien lu. bg ne suffit pas, car il veut le
# clavier ; fg le lui rend. Il compte « b c d », jusqu'à Ctrl+D.
test-jobs: KEYS = z c ret + ctrl-w + e c h o spc o k ret b g ret + f g ret + \
                  b spc c spc d ret + ctrl-d
test-jobs: MESSAGE = ^ *1  *3  *6
test-jobs:
	$(run_test)

# edit /home/n : « one », « twox » corrigé en « two », une ligne coupée et collée,
# puis annuler et refaire. Enregistrer, quitter, et Linux relit le fichier.
test-edit-file: KEYS = e d i t spc shift-dot h o semicolon e shift-dot n ret + \
                       o n e ret t z o x backspace ret up up ctrl-x down ctrl-v \
                       ctrl-w ctrl-w ctrl-y ctrl-y ctrl-s ctrl-a + e c h o spc o k ret
test-edit-file: DISK = $(COPY_DISK)
test-edit-file: COPY = $(BUILD)/qemu/$@
test-edit-file: MESSAGE = ^ok
test-edit-file:
	$(copy_image)
	$(run_test)
	$(check_copy)
	@debugfs -R "cat /home/n" $(COPY).part 2>/dev/null | tr '\n' '/' | grep -qx "two/one/" \
	    || { echo "TEST FAILED ($@, the file is not as typed)"; exit 1; }

# help | less, chercher « brings » : il doit être montré en inverse
test-less: KEYS = h e l p spc alt_r-6 spc l e s s ret + shift-dot b r i n g s ret
test-less: MESSAGE = \[7mbrings
test-less:
	$(run_test)

# top, Ctrl+Z, fg, quitter : l'écran du shell doit revenir et répondre
test-top: KEYS = t o p ret + ctrl-w + f g ret + a e c h o spc o k ret
test-top: MESSAGE = ^ok
test-top:
	$(run_test)

# wc lit « b c » sur la console 1. Sur la 2, Ctrl+C arrête sleep, mais pas lui. De
# retour sur la 1, la même ligne continue avec « d », et il la compte.
test-consoles: KEYS = z c ret + b spc c spc alt-f2 s l e e p spc shift-9 shift-9 ret + ctrl-c \
                      e c h o ret alt-left d ret + ctrl-d
test-consoles: MESSAGE = ^ *1  *3  *6
test-consoles:
	$(run_test)

# Le premier démarrage : « root » est refusé comme nom, puis deux mots de passe différents.
# Une fois denis créé, il ne peut pas lire /etc/shadow. On sort, on se trompe, on rentre,
# et le même mot de passe ouvre aussi root.
test-login: LOGIN =
test-login: WAIT_FOR = Create your account
test-login: KEYS = r o o t ret d e n i s ret d e n i s ret x ret d e n i s ret d e n i s ret \
                   c d spc shift-dot e t c ret c q t spc s h q d o z ret i d ret e x i t ret + \
                   d e n i s ret x ret d e n i s ret d e n i s ret \
                   s u spc 6 c spc i d ret d e n i s ret
test-login: TIMEOUT = 60
test-login: MESSAGE = ^uid=0(root) gid=0(root)
test-login:
	$(run_test)
	@log=$$(ls -td $(BUILD)/qemu/$@.*/ | head -n 1)serial.log; \
	for text in "The system already uses this name" "They are not the same" \
	    "The account denis is ready" "cat: shadow: permission denied" "Wrong name or password" \
	    "^uid=1000(denis) gid=1000(denis) groups=1000(denis),10(admin)"; do \
	    grep -a -q "$$text" $$log || { echo "TEST FAILED ($@: $$text, see $$log)"; exit 1; }; \
	done

# init lance des services, les relance, obéit à « service », puis arrête tout
test-init: PROGRAM = /bin/inittest
test-init: TIMEOUT = 90
test-init: MESSAGE = init test passed
test-init:
	$(run_test)

# Dans le shell : cd /bin ; ls | cat | wc > /tmp/n puis cat < /tmp/n
test-shell: KEYS = c d spc shift-dot b i n ret l s spc alt_r-6 spc c q t spc alt_r-6 spc \
                   z c spc shift-less spc shift-dot t semicolon p shift-dot n ret \
                   c q t spc less spc shift-dot t semicolon p shift-dot n ret
test-shell: PROGRAM_COUNT = $(words $(wildcard $(ROOT)/user/bin/*))
test-shell: MESSAGE = ^ *$(PROGRAM_COUNT)  *$(shell echo $$((2 * $(words $(wildcard $(ROOT)/user/bin/*))))) 
test-shell:
	$(run_test)

# Lit toute la première partition de la clé et compare son empreinte avec celle
# calculée ici
test-usb-disk: RAM = 512M
test-usb-disk: KEYS = k e r n e l spc s u semicolon spc shift-dot d e v shift-dot u s b shift-0 p shift-1 ret
test-usb-disk: MESSAGE = ^$(shell python3 -c 'import sys, zlib; print("%08x, 67108864 bytes" \
                     % zlib.crc32(open(sys.argv[1], "rb").read()[2048 * 512:][:64 << 20]))' $(IMG))
test-usb-disk:
	$(run_test)

# Le firmware démarre sur un disque SATA, que le noyau ne sait pas lire
SATA = -drive format=raw,file=$(IMG),snapshot=on,file.locking=off

# Une clé lente : elle n'apparaît qu'une fois le noyau en train de l'attendre
test-usb-late: DISK = $(SATA) -device qemu-xhci,id=usb \
                      -drive if=none,id=stick,format=raw,file=$(IMG),snapshot=on,file.locking=off
test-usb-late: WAIT_FOR = waiting for the partition
test-usb-late: KEYS = @device_add/usb-storage,drive=stick,bus=usb.0
test-usb-late: MESSAGE = @denyx
test-usb-late:
	$(run_test)

# Sans partition système, la console de secours du noyau doit répondre
test-no-root: DISK = $(SATA) -device qemu-xhci,id=usb
test-no-root: WAIT_FOR = kernel>
test-no-root: KEYS = l s ret
test-no-root: MESSAGE = ^  proc/
test-no-root: TIMEOUT = 40
test-no-root:
	$(run_test)

# Créer, écrire, lire et effacer des fichiers en mémoire, à plusieurs threads
test-files: FILETEST = /tmp/test
test-files: MESSAGE = file test passed
test-files:
	$(run_test)

# Les mêmes essais sur la partition système d'une copie de l'image, puis Linux
# vérifie cette partition (e2fsck) et relit le fichier laissé par le noyau
COPY_DISK = -drive if=none,id=stick,format=raw,file=$(COPY).img \
            -device qemu-xhci -device usb-storage,drive=stick

define copy_image
@mkdir -p $(BUILD)/qemu
@cp $(IMG) $(COPY).img
endef

define check_copy
@dd if=$(COPY).img of=$(COPY).part bs=1M skip=65 count=64 status=none
@e2fsck -fn $(COPY).part > $(COPY).log 2>&1 \
    || { cat $(COPY).log; echo "TEST FAILED ($@, damaged partition)"; exit 1; }
endef

test-ext2: FILETEST = /home/test
test-ext2: DISK = $(COPY_DISK)
test-ext2: COPY = $(BUILD)/qemu/$@
test-ext2: MESSAGE = file test passed
test-ext2:
	$(copy_image)
	$(run_test)
	$(check_copy)
	@debugfs -R "cat /home/test.txt" $(COPY).part 2>/dev/null | grep -qx "written by denyx" \
	    || { echo "TEST FAILED ($@, Linux cannot read the file)"; exit 1; }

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

# Le réseau : DHCP, ARP, ICMP, UDP et TCP, en local et vers QEMU. guestfwd fait
# répondre net_server.py à chaque connexion vers 10.0.2.100:80.
test-network: NETWORK = -netdev "user,id=n0,guestfwd=tcp:10.0.2.100:80-cmd:python3 net_server.py" \
                        -device igb,netdev=n0
test-network: PROGRAM = /bin/nettest
test-network: TIMEOUT = 90
test-network: MESSAGE = network test passed
test-network:
	$(run_test)

# Un téléphone qui partage sa connexion par USB (RNDIS), sans autre carte, puis
# débranché : ping doit marcher, puis le noyau le dire
test-usb-network: NETWORK = -netdev user,id=n0
test-usb-network: USB = -device qemu-xhci,id=usb -device usb-net,netdev=n0,bus=usb.0,id=phone
test-usb-network: KEYS = p i n g spc 6 c spc shift-2 spc shift-1 shift-0 shift-comma shift-0 shift-comma \
                         shift-2 shift-comma shift-2 ret + + + @device_del/phone
test-usb-network: MESSAGE = usbnet0: unplugged
test-usb-network:
	$(run_test)
	@log=$$(ls -td $(BUILD)/qemu/$@.*/ | head -n 1)serial.log; \
	grep -a -q "2 sent, 2 received" $$log || { echo "TEST FAILED ($@: ping, see $$log)"; exit 1; }

.PHONY: run test test-memory test-smp test-sched test-keyboard \
        test-usb-keyboard test-usb-hotplug test-no-keyboard test-files test-shell \
        test-shell-language test-edit test-jobs test-init test-user test-libc test-usb-disk test-usb-late test-no-root \
        test-login test-ext2 test-poweroff test-reboot test-edit-file test-less test-top test-consoles \
        test-network test-usb-network test-crash $(CRASH_TESTS)
