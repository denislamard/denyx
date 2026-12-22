; libc/src/setjmp.asm : setjmp et longjmp (voir include/setjmp.h)
;
; En C sur x86-64, une fonction peut abîmer la plupart des registres, mais doit rendre
; intacts RBX, RBP, R12, R13, R14, R15 et la pile (RSP). Ce sont donc les seuls à
; garder : avec l'adresse de retour, ils suffisent à reprendre là où setjmp a été appelé.
global setjmp, longjmp

bits 64
section .text

; int setjmp(jmp_buf state) : RDI = le tableau de 8 nombres
setjmp:
    mov [rdi], rbx
    mov [rdi + 8], rbp
    mov [rdi + 16], r12
    mov [rdi + 24], r13
    mov [rdi + 32], r14
    mov [rdi + 40], r15
    lea rdx, [rsp + 8]          ; la pile telle qu'elle sera après notre « ret »
    mov [rdi + 48], rdx
    mov rdx, [rsp]              ; l'adresse de retour, posée sur la pile par « call »
    mov [rdi + 56], rdx
    xor eax, eax                ; le premier retour : 0
    ret

; void longjmp(jmp_buf state, int value) : RDI = le tableau, ESI = ce que setjmp renverra
longjmp:
    mov eax, esi
    test eax, eax
    jnz .restore
    inc eax                     ; jamais 0 : ce serait pris pour le premier retour
.restore:
    mov rbx, [rdi]
    mov rbp, [rdi + 8]
    mov r12, [rdi + 16]
    mov r13, [rdi + 24]
    mov r14, [rdi + 32]
    mov r15, [rdi + 40]
    mov rsp, [rdi + 48]
    jmp [rdi + 56]              ; comme si setjmp revenait, avec EAX = value

section .note.GNU-stack noalloc noexec nowrite progbits
