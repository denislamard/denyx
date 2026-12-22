; libc/crt0.asm : le début de chaque programme
;
; « crt0 » est son nom habituel (C runtime, partie 0). Il n'est pas dans libc.a :
; l'éditeur de liens ne prend dans une bibliothèque que ce qu'on y appelle, or
; personne n'appelle _start. On le donne donc à part, en premier.
extern main, exit, environ
global _start

bits 64
section .text

; Le noyau saute ici. En haut de la pile : argc, puis les adresses des arguments, et
; celles des variables d'environnement.
_start:
    xor ebp, ebp
    mov rdi, [rsp]              ; argc
    lea rsi, [rsp + 8]          ; argv, terminé par un 0
    lea rdx, [rsi + rdi * 8 + 8]
    mov [environ], rdx          ; puis l'environnement
    call main
    mov edi, eax                ; ce que main renvoie est le résultat du programme
    call exit

section .note.GNU-stack noalloc noexec nowrite progbits
