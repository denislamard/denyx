; kernel/arch/x86_64/entry.asm : les portes d'entrée du noyau
;
; Quand une interruption survient, le processeur empile SS, RSP, RFLAGS, CS et
; RIP, puis saute à l'adresse donnée par l'IDT. Il ne dit pas QUEL numéro s'est
; produit : il faut donc une petite entrée par numéro, soit 256.
;
; Pour certaines exceptions, il empile aussi un code d'erreur. Pour les autres,
; on empile 0 à la place : la pile a ainsi toujours la même forme, celle de
; struct interrupt_frame (interrupts.h).

;
; Le registre GS. Dans le noyau, il donne l'adresse de la struct cpu. Le programme
; en ring 3 a le sien, et « swapgs » échange les deux : à faire une fois en
; entrant depuis le ring 3, et une fois en y retournant, jamais entre les deux.

%define USER_DS 0x1B                ; comme dans gdt.h
%define USER_CS 0x23
%define CPU_USER_RSP   8            ; positions dans struct cpu (smp.h)
%define CPU_KERNEL_RSP 16
%define FRAME_CS       144          ; position de CS dans struct interrupt_frame
MSR_GS_BASE equ 0xC0000101

bits 64
extern interrupt_dispatch, syscall_dispatch
global interrupt_entries, syscall_entry, user_enter

section .text

%macro SAVE_REGISTERS 0
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
%endmacro

; Retire aussi le numéro et le code d'erreur
%macro RESTORE_REGISTERS 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
%endmacro

%assign i 0
%rep 256
entry_%+i:
  %if !(i == 8 || (i >= 10 && i <= 14) || i == 17 || i == 21 || i == 29 || i == 30)
    push 0                      ; pas de code d'erreur : on en met un faux
  %endif
    push i
  %if i == 2 || i == 8 || i == 18
    jmp save_and_call_anywhere
  %else
    jmp save_and_call
  %endif
%assign i i+1
%endrep

save_and_call:
    SAVE_REGISTERS
    test byte [rsp + FRAME_CS], 3   ; d'où venait-on ?
    jz .in_kernel
    swapgs
.in_kernel:
    cld                         ; le C suppose que les copies vont en avant
    mov rdi, rsp                ; 1er argument : l'adresse de tout ce qu'on
    call interrupt_dispatch     ; vient d'empiler
return_from_interrupt:
    test byte [rsp + FRAME_CS], 3
    jz .to_kernel
    swapgs
.to_kernel:
    RESTORE_REGISTERS
    iretq                       ; reprend là où on avait été interrompu

; NMI, faute double et panne du matériel surviennent n'importe où, même au début
; de syscall_entry : déjà dans le noyau, mais encore avec le GS du programme. On
; regarde donc GS lui-même : une adresse du noyau a son bit le plus haut à 1.
save_and_call_anywhere:
    SAVE_REGISTERS
    xor ebx, ebx                ; RBX survit à l'appel : faut-il le remettre ?
    mov ecx, MSR_GS_BASE
    rdmsr
    test edx, edx
    js .kernel_gs
    swapgs
    inc ebx
.kernel_gs:
    cld
    mov rdi, rsp
    call interrupt_dispatch
    test ebx, ebx
    jz .done
    swapgs
.done:
    RESTORE_REGISTERS
    iretq

; L'instruction « syscall » d'un programme arrive ici. Elle est plus rapide qu'une
; interruption parce qu'elle fait très peu : RCX = où revenir, R11 = RFLAGS, et
; interruptions coupées. La pile est encore celle du programme : on ne peut pas
; s'y fier, donc on passe tout de suite sur celle du noyau.
;
; On empile ensuite la même chose qu'une interruption : fork et exec peuvent ainsi
; copier ou remplacer tout l'état du programme.
syscall_entry:
    swapgs
    mov [gs:CPU_USER_RSP], rsp
    mov rsp, [gs:CPU_KERNEL_RSP]
    push USER_DS
    push qword [gs:CPU_USER_RSP]
    push r11
    push USER_CS
    push rcx
    push 0                      ; code d'erreur
    push 256                    ; numéro : aucune interruption n'a celui-là
    SAVE_REGISTERS
    mov rdi, rsp
    call syscall_dispatch
    cli                         ; jusqu'au retour, la pile n'est plus sûre
    RESTORE_REGISTERS
    mov rcx, [rsp]              ; RIP
    mov r11, [rsp + 16]         ; RFLAGS
    mov rsp, [rsp + 24]
    swapgs
    o64 sysret

; void user_enter(struct interrupt_frame *f) : commence ou reprend un programme
; dont l'état est dans f. On fait semblant de finir une interruption.
user_enter:
    cli
    mov rsp, rdi
    jmp return_from_interrupt

; La liste des 256 adresses, pour remplir l'IDT
section .rodata
align 8
interrupt_entries:
%assign i 0
%rep 256
    dq entry_%+i
%assign i i+1
%endrep

section .note.GNU-stack noalloc noexec nowrite progbits
