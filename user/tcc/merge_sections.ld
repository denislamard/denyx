/* user/tcc/merge_sections.ld : regrouper les morceaux d'un fichier objet de la libc
 *
 * La libc est compilée avec -ffunction-sections : chaque fonction est dans son propre
 * morceau (« .text.printf », « .text.puts »...), pour que ld puisse laisser de côté
 * celles dont un programme ne se sert pas. tcc ne sait pas faire ce tri, et recopierait
 * ces centaines de morceaux tels quels, avec leur nom, dans chaque programme.
 *
 * « ld -r » avec ce fichier refait donc chaque .o avec un seul morceau par nature :
 * le code, les constantes, les variables qui ont une valeur de départ, et les autres. */
SECTIONS {
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.* COMMON) }
}
