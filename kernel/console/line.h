// kernel/console/line.h : lire une ligne tapée au clavier
#ifndef LINE_H
#define LINE_H

// Attend une ligne et la range dans `text`, en UTF-8 et sans le \n final, sur
// `size` octets au plus, 0 final compris. Le texte s'affiche pendant la frappe.
// Retour arrière efface un caractère, Ctrl+C abandonne la ligne, et Ctrl+D sur une
// ligne vide annonce qu'il n'y en aura plus.
// LINE_NOT_OURS : le programme n'est plus au premier plan, il faudra recommencer.
enum { LINE_ABANDONED, LINE_READ, LINE_END, LINE_NOT_OURS };
int read_line(char *text, int size);

// Ctrl+C a-t-il été tapé ? À regarder de temps en temps pendant une commande
// longue. Les autres touches tapées entre-temps sont oubliées.
int ctrl_c_pressed(void);

#endif
