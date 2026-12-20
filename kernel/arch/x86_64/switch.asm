; kernel/arch/x86_64/switch.asm : passer d'un thread à un autre
;
;   void switch_context(uint64_t *old_rsp, uint64_t new_rsp);
;
; Un thread arrêté est tout entier sur sa pile. On y range les registres que
; le C s'attend à retrouver après un appel de fonction, puis on change de pile :
; le « ret » final revient alors dans l'AUTRE thread, là où lui-même avait
; appelé switch_context. Les autres registres sont déjà sauvés par l'appelant.

bits 64
global switch_context

section .text
switch_context:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp                  ; où retrouver l'ancien thread
    mov rsp, rsi                    ; la pile du nouveau
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
