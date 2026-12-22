# user/lib/ssl : le chiffrement de https, avec BearSSL (https://bearssl.org)
#
#   bearssl/   la bibliothèque, telle que l'auteur la distribue (version 0.6, licence
#              MIT : bearssl/LICENSE.txt). On n'y change rien : elle se règle d'ici.
#
# Le résultat est dans build/user/lib/ssl/ :
#   include/        bearssl.h et les autres en-têtes
#   libbearssl.a    le code compilé, comme libc.a
#
# BearSSL n'utilise de la libc que memcpy, memset, strlen... et time(). Elle ne fait
# jamais malloc : la place pour une connexion est donnée par le programme.
include ../../../common.mk

SSL = $(BUILD)/user/lib/ssl

# Les réglages de BearSSL (voir bearssl/src/config.h) :
#   BR_USE_URANDOM=0    pas de /dev/urandom à la manière de Linux : le hasard vient de
#                       l'instruction RDRAND du processeur, et le programme en ajoute
#                       de /dev/random (wget le fait)
#   BR_USE_UNIX_TIME=1  la date du jour avec time(), pour savoir si un certificat
#                       est encore valable
# Les autres options sont celles de la libc. Pas de -Wall : ce n'est pas notre code.
CFLAGS = -std=c11 -O2 -ffreestanding -fno-stack-protector -fno-pie -fcf-protection=none \
         -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections \
         -nostdinc -isystem $(shell gcc -print-file-name=include) -I$(LIBC)/include \
         -Ibearssl/inc -Ibearssl/src -DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=1 -MMD -MP

SOURCES = $(wildcard bearssl/src/*.c bearssl/src/*/*.c)
OBJ     = $(patsubst bearssl/src/%.c,$(SSL)/obj/%.o,$(SOURCES))
HEADERS = $(patsubst bearssl/inc/%,$(SSL)/include/%,$(wildcard bearssl/inc/*.h))

all: $(SSL)/libbearssl.a $(HEADERS)
	$(NOTHING)

$(SSL)/include/%.h: bearssl/inc/%.h
	@mkdir -p $(@D)
	$(Q)cp $< $@

$(SSL)/obj/%.o: bearssl/src/%.c makefile ../../../common.mk
	@mkdir -p $(@D)
	$(call say,CC,$<)
	$(Q)gcc $(CFLAGS) -c -o $@ $<

$(SSL)/libbearssl.a: $(OBJ)
	@mkdir -p $(@D)
	$(call say,AR,$@)
	$(Q)rm -f $@
	$(Q)ar rcs $@ $(OBJ)

-include $(OBJ:.o=.d)

.PHONY: all
