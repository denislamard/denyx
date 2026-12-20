/* kernel/arch/x86_64/kernel.ld : la disposition du noyau en mémoire
 *
 * Trois segments, chacun avec ses droits et ses propres pages :
 *   code       lecture + exécution   (flags 5)
 *   constantes lecture seule         (flags 4)
 *   donnees    lecture + écriture    (flags 6)
 */
ENTRY(kmain)

PHDRS
{
    code       PT_LOAD FLAGS(5);
    constantes PT_LOAD FLAGS(4);
    donnees    PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0xFFFFFFFF80000000;         /* KERNEL_VIRT dans boot/loader.h */
    .text   : { *(.text .text.*) } :code
    . = ALIGN(4096);
    kernel_text_end = .;            /* ces limites servent à mm/vmm.c */
    .rodata : { *(.rodata .rodata.*) } :constantes
    . = ALIGN(4096);
    kernel_rodata_end = .;
    .data   : { *(.data .data.*) } :donnees
    .bss    : { *(.bss .bss.* COMMON) } :donnees
    kernel_end = .;
    /DISCARD/ : { *(.comment) *(.note.*) }
}
