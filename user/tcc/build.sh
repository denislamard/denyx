# /usr/src/tcc/build.sh : recompiler tcc dans denyx, avec tcc lui-même
#
#   cd /usr/src/tcc
#   sh build.sh /tmp/tcc2               fabrique /tmp/tcc2 avec le tcc de /bin
#   TCC=/tmp/tcc2 sh build.sh /tmp/tcc3     ... ou avec un autre tcc
#
# Les trois fichiers et leurs options sont ceux de user/tcc/makefile :
#   tinycc/tcc.c      le programme (-DONE_SOURCE=0 : sans y inclure libtcc.c)
#   tinycc/libtcc.c   le compilateur, qui inclut tous les autres fichiers .c
#   denyx.c           fait de -static l'option par défaut (-Dtcc_new=denyx_tcc_new)
if [ "$1" = "" ]; then
    echo "usage: sh build.sh output-file"
    exit 1
fi
if [ "$TCC" = "" ]; then
    TCC=tcc
fi
$TCC -I. -Itinycc -DONE_SOURCE=0 -Dtcc_new=denyx_tcc_new -c tinycc/tcc.c -o $1.tcc.o || exit 1
$TCC -I. -Itinycc -c tinycc/libtcc.c -o $1.libtcc.o || exit 1
$TCC -I. -Itinycc -c denyx.c -o $1.denyx.o || exit 1
$TCC -o $1 $1.tcc.o $1.libtcc.o $1.denyx.o || exit 1
rm $1.tcc.o $1.libtcc.o $1.denyx.o
