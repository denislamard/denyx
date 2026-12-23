// poll.h : attendre plusieurs fichiers ouverts à la fois
//
// read n'attend qu'un fichier. Pour surveiller à la fois le clavier et une socket :
//   struct pollfd list[2] = { { 0, POLLIN, 0 }, { fd, POLLIN, 0 } };
//   poll(list, 2, -1);                  // dort jusqu'à ce que l'un des deux soit prêt
//   if (list[1].revents & POLLIN) ...   // read(fd) ne ferait pas attendre
// Sur la console, POLLIN dit qu'une touche a été tapée : elle se prend avec read_key
// (denyx/system.h), car read attendrait encore la fin de la ligne.
#ifndef _POLL_H
#define _POLL_H

#define POLLIN   1          // lire ne ferait pas attendre (ou donnerait la fin)
#define POLLOUT  4          // écrire non plus
// Ceux-ci sont toujours signalés dans revents, sans avoir à les demander
#define POLLERR  8          // la connexion s'est mal finie
#define POLLHUP  16         // l'autre bout est fermé
#define POLLNVAL 32         // ce numéro n'est pas un fichier ouvert

struct pollfd {
    int fd;                 // négatif : entrée ignorée
    short events;           // ce qu'on attend
    short revents;          // ce qui est vrai, rempli par poll
};
typedef unsigned long nfds_t;

// ms : 0 = ne pas attendre, -1 = sans limite. Renvoie combien d'entrées ont un revents
// non nul, 0 si rien n'est venu à temps, -1 en cas d'erreur (EINTR : un signal).
int poll(struct pollfd *list, nfds_t count, int ms);

#endif
