; kernel/arch/x86_64/trampoline.asm : les premiers pas d'un processeur réveillé
;
; Un processeur réveillé démarre comme en 1978 : en mode réel, 16 bits, sans
; pagination, et seulement dans le premier Mo de mémoire. Ce code est donc
; copié dans une page sous 1 Mo (smp.c), et fait passer le processeur par
; toutes les étapes :
;
;   mode réel (16 bits) -> mode protégé (32 bits) -> mode long (64 bits)
;
; Il ne sait pas d'avance où il sera copié. EBX contient l'adresse de la page,
; et AT(x) la position de x dans la page.

%define AT(x) ((x) - trampoline_start)

CR0_PROTECTED equ 0x00000011        ; PE (mode protégé) + ET (toujours à 1)
CR0_LONG      equ 0x80010033        ; + PG (pagination), WP, NE, MP
CR4_START     equ 0x00000060        ; PAE (exigé par le mode long) + MCE
MSR_EFER      equ 0xC0000080

global trampoline_start, trampoline_data, trampoline_end

section .rodata
align 16

bits 16
trampoline_start:
    cli
    cld
    mov ax, cs                      ; CS = adresse de la page / 16
    mov ds, ax
    xor ebx, ebx
    mov bx, ax
    shl ebx, 4                      ; EBX = adresse de la page

    ; Compléter les adresses qui dépendent de la page
    lea eax, [ebx + AT(gdt)]
    mov [AT(gdtr) + 2], eax
    lea eax, [ebx + AT(mode32)]
    mov [AT(jump32)], eax
    lea eax, [ebx + AT(mode64)]
    mov [AT(jump64)], eax

    o32 lgdt [AT(gdtr)]
    mov eax, CR0_PROTECTED          ; met aussi le cache en service, que le
    mov cr0, eax                    ; réveil avait coupé
    jmp dword far [AT(jump32)]      ; un saut lointain charge CS

bits 32
mode32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax

    mov eax, CR4_START
    mov cr4, eax
    mov eax, [ebx + AT(cr3_value)]  ; des tables de pages provisoires
    mov cr3, eax
    mov ecx, MSR_EFER
    xor edx, edx
    mov eax, [ebx + AT(efer_value)] ; LME (mode long), et NXE si possible
    wrmsr
    mov eax, CR0_LONG               ; la pagination démarre : avec LME, c'est
    mov cr0, eax                    ; ce qui active le mode long
    jmp far [ebx + AT(jump64)]

bits 64
mode64:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov rsp, [rbx + AT(stack_value)]
    mov rdi, [rbx + AT(cpu_value)]  ; 1er argument de la fonction C
    mov rax, [rbx + AT(entry_value)]
    xor ebp, ebp
    push 0                          ; fausse adresse de retour
    jmp rax

align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF           ; 0x08 : code 32 bits
    dq 0x00CF92000000FFFF           ; 0x10 : données
    dq 0x00AF9A000000FFFF           ; 0x18 : code 64 bits
gdtr:
    dw gdtr - gdt - 1
    dd 0
jump32:
    dd 0
    dw 0x08
jump64:
    dd 0
    dw 0x18

; Rempli par smp.c : struct trampoline_data
align 8
trampoline_data:
stack_value: dq 0
cpu_value:   dq 0
entry_value: dq 0
cr3_value:   dd 0
efer_value:  dd 0
trampoline_end:

section .note.GNU-stack noalloc noexec nowrite progbits
