# user/tcc : le compilateur C de denyx, TinyCC (https://bellard.org/tcc/)
#
#   tinycc/    le compilateur, tel que ses auteurs le distribuent : la branche « mob »
#              de https://repo.or.cz/tinycc.git, révision 3d75aa81 du 2026-12-18
#              (version 0.9.28rc). Licence LGPL 2.1 : tinycc/COPYING. On n'y change
#              rien : il se règle d'ici. Seul son fichier .gitignore a été retiré, car
#              il aurait fait oublier deux de ses fichiers à git.
#   config.h   ses réglages pour denyx
#   denyx.c    fait de « -static » son option par défaut
#   empty.asm  un fichier objet vide (crti.o et crtn.o)
#   merge_sections.ld   prépare la libc pour tcc
#   build.sh   recompile tcc dans denyx (copié dans /usr/src/tcc/)
#   examples/  des programmes à compiler dans denyx (copiés dans /usr/src/examples/)
#
# tcc est un seul programme qui fait tout : il lit le C, écrit le code machine, et
# assemble le programme final avec la bibliothèque (l'édition de liens).
#
# Cette brique fabrique trois choses dans build/user/tcc/ :
#
#   1. host/tcc : tcc compilé pour Linux, mais réglé pour denyx. C'est un compilateur
#      « croisé » : il tourne sur ce PC et fabrique des programmes pour denyx. Il sert
#      ici à compiler libtcc1.a, et permet d'essayer tcc sans démarrer denyx :
#          build/user/tcc/host/tcc hello.c -o hello
#
#   2. /bin/tcc : le même tcc, compilé cette fois pour denyx par gcc, avec notre libc.
#      Il est posé dans build/user/programs/ avec les autres programmes.
#
#   3. rootfs/ : ce qu'il faut dans denyx pour compiler, que la brique rootfs recopie
#      sur la partition système :
#          /usr/include/            les en-têtes de la libc (stdio.h...)
#          /usr/lib/libc.a          la libc, où tcc prend les fonctions appelées
#          /usr/lib/crt1.o          le début de chaque programme (notre crt0.o)
#          /usr/lib/crti.o, crtn.o  deux fichiers vides que tcc réclame
#          /usr/lib/tcc/include/    les en-têtes propres au compilateur (stdarg.h...)
#          /usr/lib/tcc/libtcc1.a   les fonctions que le code de tcc appelle lui-même :
#                                   va_arg, alloca, certaines conversions de nombres
#          /usr/src/tcc/            les sources de tcc, pour le recompiler dans denyx
#                                   (cd /usr/src/tcc ; sh build.sh /tmp/tcc2)
#          /usr/src/bin/            les sources des programmes de /bin
#          /usr/src/examples/       un premier programme à compiler
#
# Ce qui ne marche pas dans denyx : « tcc -run » et « -ftest-coverage » (voir LIBTCC1
# plus bas), « -bt » et « -b » (voir config.h).
include ../../common.mk

TCC      = $(BUILD)/user/tcc
STAGE    = $(TCC)/rootfs
DONE     = $(TCC)/rootfs.done
HOST_TCC = $(TCC)/host/tcc
PROGRAM  = $(BUILD)/user/programs/tcc

# tcc.c est le programme, libtcc.c le compilateur (il inclut tous les autres .c)
SOURCES = tinycc/tcc.c tinycc/libtcc.c denyx.c
# -DONE_SOURCE=0 : compiler tcc.c seul, sans y inclure libtcc.c
# -Dtcc_new=... : voir denyx.c
tcc.o-FLAGS = -DONE_SOURCE=0 -Dtcc_new=denyx_tcc_new

all: $(PROGRAM) $(DONE)
	$(NOTHING)

# ── 1. Le tcc qui tourne sous Linux ──
# Il cherche les en-têtes et les bibliothèques de denyx dans rootfs/, au lieu de « / »
# -Wno-unused-result : un avertissement d'Ubuntu, que les auteurs de tcc coupent aussi
HOST_FLAGS = -O2 -Wno-unused-result -I. -Itinycc -DCONFIG_SYSROOT='"$(STAGE)"' \
             -DCONFIG_TCCDIR='"$(STAGE)/usr/lib/tcc"'

# Un seul gcc pour tout : c'est le compilateur d'Ubuntu, avec sa propre libc.
# -lm : ldexpl est dans la bibliothèque de mathématiques.
$(HOST_TCC): $(SOURCES) config.h $(wildcard tinycc/*.c tinycc/*.h) makefile ../../common.mk
	@mkdir -p $(@D)
	$(call say,HOSTCC,$@)
	$(Q)gcc $(HOST_FLAGS) $(tcc.o-FLAGS) -c -o $(@D)/tcc.o tinycc/tcc.c
	$(Q)gcc $(HOST_FLAGS) -c -o $(@D)/libtcc.o tinycc/libtcc.c
	$(Q)gcc $(HOST_FLAGS) -c -o $(@D)/denyx.o denyx.c
	$(Q)gcc -o $@ $(@D)/tcc.o $(@D)/libtcc.o $(@D)/denyx.o -lm

# ── 2. Le tcc de denyx ──
# Les options des programmes de user/makefile. -std=gnu11 : tcc se sert de quelques
# écritures propres à gcc. Pas de -Wall : ce n'est pas notre code.
CFLAGS = -std=gnu11 -O2 -ffreestanding -fno-stack-protector -fno-pie -fcf-protection=none \
         -fno-asynchronous-unwind-tables -nostdinc -isystem $(shell gcc -print-file-name=include) \
         -I$(LIBC)/include -I. -Itinycc -MMD -MP
LDFLAGS = -nostdlib -static -z max-page-size=4096 -z separate-code -z noexecstack \
          --gc-sections --build-id=none -s
OBJ = $(patsubst %.c,$(TCC)/obj/%.o,$(notdir $(SOURCES)))

# vpath : chercher aussi les .c dans tinycc/
# $($(@F)-FLAGS) : les options en plus pour ce fichier-là (tcc.o-FLAGS), s'il en a
vpath %.c tinycc
$(TCC)/obj/%.o: %.c config.h makefile ../../common.mk
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(CFLAGS) $($(@F)-FLAGS) -c -o $@ $<

$(PROGRAM): $(OBJ) $(LIBC)/lib/crt0.o $(LIBC)/lib/libc.a
	@mkdir -p $(@D)
	$(call say,LD,$@)
	$(Q)ld $(LDFLAGS) -o $@ $(LIBC)/lib/crt0.o $(OBJ) -L$(LIBC)/lib -lc

# ── 3. Ce qui va dans denyx ──
# La libc : les mêmes .o que dans libc.a (« ar t » en donne la liste), chacun refait par
# « ld -r » pour regrouper ses morceaux (voir merge_sections.ld). La brique libc est
# déjà passée. --strip-debug : sans les informations de débogage, qui triplent leur taille.
LIBC_OBJ := $(shell ar t $(LIBC)/lib/libc.a 2>/dev/null)

$(TCC)/libc/%.o: $(LIBC)/obj/%.o merge_sections.ld
	@mkdir -p $(@D)
	$(Q)ld -r -T merge_sections.ld --strip-debug -o $@ $<

$(TCC)/lib/libc.a: $(LIBC_OBJ:%=$(TCC)/libc/%) $(LIBC)/lib/libc.a
	@mkdir -p $(@D)
	$(call say,AR,$@)
	$(Q)rm -f $@
	$(Q)ar rcs $@ $(LIBC_OBJ:%=$(TCC)/libc/%)

$(TCC)/lib/empty.o: empty.asm
	@mkdir -p $(@D)
	$(call say,AS,$<)
	$(Q)nasm -f elf64 -o $@ $<

# libtcc1.a pour x86-64 : la liste vient de tinycc/lib/Makefile. Deux fichiers manquent :
#   tcov      (« -ftest-coverage », qui compte les lignes exécutées) verrouille son
#             fichier de résultats, ce que denyx ne sait pas faire
#   runmain   (« tcc -run », qui lance le programme sans l'écrire sur le disque) remplace
#             exit et atexit par les siens. Avec une libc statique, ils s'y trouvent
#             déjà : « defined twice ». tcc -run ne marche donc pas encore dans denyx.
LIBTCC1 = libtcc1 stdatomic atomic builtin alloca alloca-bt va_list dsohandle

# Elle est compilée par tcc lui-même : gcc ne comprendrait pas tout. Les fichiers .S
# sont de l'assembleur, que tcc sait lire aussi.
# -nostdinc -I... : rootfs/ n'existe pas encore, on lui montre les en-têtes où ils sont
LIBTCC1_FLAGS = -nostdinc -Itinycc/include -I$(LIBC)/include

$(TCC)/libtcc1/%.o: tinycc/lib/%.c $(HOST_TCC)
	@mkdir -p $(@D)
	$(call say,TCC,$<)
	$(Q)$(HOST_TCC) $(LIBTCC1_FLAGS) -c -o $@ $<

$(TCC)/libtcc1/%.o: tinycc/lib/%.S $(HOST_TCC)
	@mkdir -p $(@D)
	$(call say,TCC,$<)
	$(Q)$(HOST_TCC) $(LIBTCC1_FLAGS) -c -o $@ $<

$(TCC)/lib/libtcc1.a: $(LIBTCC1:%=$(TCC)/libtcc1/%.o)
	@mkdir -p $(@D)
	$(call say,AR,$@)
	$(Q)rm -f $@
	$(Q)ar rcs $@ $^

# Les sources de tcc : seulement ce qui sert pour x86-64, et de quoi le recompiler
TCC_SOURCES := $(wildcard tinycc/*.h tinycc/*.def tinycc/tcc*.c tinycc/libtcc.c tinycc/x86_64-*.c \
                 tinycc/i386-asm.c tinycc/include/*.h tinycc/lib/*.c tinycc/lib/*.S) \
               tinycc/COPYING tinycc/README tinycc/RELICENSING tinycc/VERSION \
               config.h denyx.c build.sh

# Tout ce qui est recopié. Dossiers compris : un fichier retiré change la date du sien.
CONTENT := $(shell find $(LIBC)/include ../bin examples) $(TCC_SOURCES) $(LIBC)/lib/crt0.o $(LIBC)/lib/libm.a \
           $(addprefix $(TCC)/lib/,libc.a libtcc1.a empty.o)

# Comme la brique rootfs : on repart d'un dossier vide, pour ne pas garder un fichier
# retiré du projet. « cp --parents » recrée les dossiers du chemin (tinycc/lib/...).
$(DONE): $(CONTENT) makefile ../../common.mk
	$(call say,USR,$(STAGE)/usr)
	$(Q)rm -rf $(STAGE)
	$(Q)mkdir -p $(STAGE)/usr/lib/tcc $(STAGE)/usr/src/tcc
	$(Q)cp -r $(LIBC)/include $(STAGE)/usr/include
	$(Q)cp $(TCC)/lib/libc.a $(STAGE)/usr/lib/libc.a
	$(Q)cp $(LIBC)/lib/libm.a $(STAGE)/usr/lib/libm.a
	$(Q)cp $(LIBC)/lib/crt0.o $(STAGE)/usr/lib/crt1.o
	$(Q)cp $(TCC)/lib/empty.o $(STAGE)/usr/lib/crti.o
	$(Q)cp $(TCC)/lib/empty.o $(STAGE)/usr/lib/crtn.o
	$(Q)cp -r tinycc/include $(STAGE)/usr/lib/tcc/include
	$(Q)cp $(TCC)/lib/libtcc1.a $(STAGE)/usr/lib/tcc/libtcc1.a
	$(Q)cp --parents $(TCC_SOURCES) $(STAGE)/usr/src/tcc/
	$(Q)cp -r ../bin $(STAGE)/usr/src/bin
	$(Q)cp -r examples $(STAGE)/usr/src/examples
	$(Q)touch $@

-include $(OBJ:.o=.d)

# Garder les .o intermédiaires, que make prendrait pour des fichiers provisoires
.SECONDARY:
.PHONY: all
