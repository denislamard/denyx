// kernel/console/line.h : lire une ligne tapée au clavier
#ifndef LINE_H
#define LINE_H

// Attend une ligne et la range dans `text`, en UTF-8 et sans le \n final, sur
// `size` octets au plus, 0 final compris. Le texte s'affiche pendant la frappe.
// Retour arrière efface un caractère ; Ctrl+C abandonne la ligne (renvoie 0).
int read_line(char *text, int size);

#endif
