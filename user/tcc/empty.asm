; user/tcc/empty.asm : un fichier objet vide, pour crti.o et crtn.o
;
; tcc lie chaque programme avec trois fichiers de la bibliothèque C, comme sous Linux :
;   crt1.o    le début du programme (_start) : c'est notre crt0.o, sous ce nom
;   crti.o    le début, et crtn.o la fin, de deux fonctions spéciales (_init, _fini)
;             que denyx n'a pas : ils existent, mais ne contiennent rien
bits 64
section .note.GNU-stack noalloc noexec nowrite progbits
