# Un petit projet pour denyx, compilé sur le PC avec denyx-cc
#
#   make          fabrique le programme « hello »
#   make clean    efface ce qui a été fabriqué
#
# Il est en deux morceaux, comme beaucoup de logiciels : une bibliothèque
# (libgreet.a, faite de greet.c) et un programme qui s'en sert (hello.c).
# Pour commencer son propre projet : recopier ce dossier, et changer les noms.
#
# CC et AR sont les noms que make donne d'habitude au compilateur et à l'outil des
# bibliothèques. Presque tous les makefiles s'en servent : pour compiler pour denyx un
# logiciel écrit pour Linux, il suffit souvent de les remplacer en lançant make, sans
# toucher à son makefile :
#     make CC=denyx-cc AR=denyx-ar
# Ici, ils sont réglés une fois pour toutes. denyx-cc et denyx-ar doivent être dans le
# PATH (voir sdk/makefile).
CC = denyx-cc
AR = denyx-ar

# Les options sont celles de clang, que denyx-cc lui transmet :
# -O2 : optimiser ; -Wall -Wextra : signaler ce qui est douteux
# -MMD -MP : noter dans un fichier .d les en-têtes que chaque .c inclut, pour
#       recompiler ce qu'il faut quand greet.h change
CFLAGS = -std=c11 -O2 -Wall -Wextra -MMD -MP
# -s : sans les informations de débogage, pour un programme plus petit
LDFLAGS = -s

all: hello

# Du C vers un fichier .o. $< est le fichier .c, $@ le fichier à fabriquer.
%.o: %.c makefile
	$(CC) $(CFLAGS) -c -o $@ $<

# La bibliothèque : une archive de fichiers .o (ici, un seul)
libgreet.a: greet.o
	rm -f $@
	$(AR) rcs $@ greet.o

# Le programme. -L. -lgreet : chercher « libgreet.a » dans ce dossier. Elle vient après
# hello.o, car l'éditeur de liens n'y prend que ce qui manque à ce qu'il a déjà lu.
# denyx-cc ajoute lui-même la libc et le début du programme.
hello: hello.o libgreet.a
	$(CC) $(LDFLAGS) -o $@ hello.o -L. -lgreet

clean:
	rm -f hello libgreet.a *.o *.d

-include $(wildcard *.d)

.PHONY: all clean
