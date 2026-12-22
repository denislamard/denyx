; libc/src/syscall.asm : le passage au noyau
global syscall, syscall6, signal_return

bits 64
section .text

; long syscall(long number, long a, long b, long c)
; Le C passe ses arguments dans RDI, RSI, RDX et RCX. Le noyau attend le numéro
; dans RAX, puis RDI, RSI et RDX : on décale tout d'un cran.
syscall:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    syscall
    ret

; long syscall6(long number, long a, long b, long c, long d, long e, long f)
; Les six arguments du noyau : RDI, RSI, RDX, R10, R8, R9. Le dernier est sur la pile.
syscall6:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, [rsp + 8]
    syscall
    ret

; Là où revient une fonction appelée par un signal. Le noyau rend tout ce qu'il avait
; gardé : cet appel ne revient donc jamais ici.
signal_return:
    mov eax, 1014               ; SYS_SIGNAL_RETURN, vérifié dans system.c
    syscall

section .note.GNU-stack noalloc noexec nowrite progbits
