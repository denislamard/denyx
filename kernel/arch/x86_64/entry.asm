; kernel/arch/x86_64/entry.asm : les portes d'entrée des interruptions
;
; Quand une interruption survient, le processeur empile SS, RSP, RFLAGS, CS et
; RIP, puis saute à l'adresse donnée par l'IDT. Il ne dit pas QUEL numéro s'est
; produit : il faut donc une petite entrée par numéro, soit 256.
;
; Pour certaines exceptions, il empile aussi un code d'erreur. Pour les autres,
; on empile 0 à la place : la pile a ainsi toujours la même forme, celle de
; struct interrupt_frame (interrupts.h).

bits 64
extern interrupt_dispatch
global interrupt_entries

section .text

%assign i 0
%rep 256
entry_%+i:
  %if !(i == 8 || (i >= 10 && i <= 14) || i == 17 || i == 21 || i == 29 || i == 30)
    push 0                      ; pas de code d'erreur : on en met un faux
  %endif
    push i
    jmp save_and_call
%assign i i+1
%endrep

save_and_call:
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
    cld                         ; le C suppose que les copies vont en avant
    mov rdi, rsp                ; 1er argument : l'adresse de tout ce qu'on
    call interrupt_dispatch     ; vient d'empiler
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
    add rsp, 16                 ; retire le numéro et le code d'erreur
    iretq                       ; reprend là où on avait été interrompu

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
