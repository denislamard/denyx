// errno.h : pourquoi la dernière fonction a échoué
//
// Une fonction qui échoue renvoie -1 (ou 0 pour un pointeur) et met la raison dans
// errno. Les numéros sont ceux de Linux. Le noyau, lui, renvoie directement l'opposé
// (ERROR_NOT_FOUND = -2 = -ENOENT, voir common/error_codes.h) : les fonctions de la
// libc le rangent dans errno. strerror(errno) en donne le texte.
#ifndef _ERRNO_H
#define _ERRNO_H

extern int errno;

#define EPERM            1      // pas permis
#define ENOENT           2      // ce fichier ou ce dossier n'existe pas
#define ESRCH            3      // pas de tel processus
#define EINTR            4      // interrompu par un signal
#define EIO              5      // erreur d'entrée-sortie
#define E2BIG            7      // trop d'arguments
#define ENOEXEC          8      // pas un programme
#define EBADF            9      // ce numéro de fichier n'est pas ouvert
#define ECHILD          10      // pas d'enfant
#define EAGAIN          11      // réessayer plus tard
#define EWOULDBLOCK     EAGAIN
#define ENOMEM          12      // plus de mémoire
#define EACCES          13      // droits insuffisants
#define EFAULT          14      // mauvaise adresse
#define EBUSY           16      // occupé
#define EEXIST          17      // existe déjà
#define EXDEV           18      // pas sur le même disque
#define ENODEV          19      // le périphérique a disparu
#define ENOTDIR         20      // pas un dossier
#define EISDIR          21      // c'est un dossier
#define EINVAL          22      // pas possible ici
#define EMFILE          24      // trop de fichiers ouverts
#define ENOTTY          25      // pas la console
#define ENOSPC          28      // plus de place
#define ESPIPE          29      // pas de position (un tube...)
#define EROFS           30      // en lecture seule
#define EPIPE           32      // personne ne lit ce tube
#define EDOM            33      // hors du domaine d'une fonction de math.h (libc seule)
#define ERANGE          34      // résultat trop grand
#define EILSEQ          84      // pas un caractère valable (libc seule)
#define ENAMETOOLONG    36      // nom trop long
#define ENOSYS          38      // appel système inconnu
#define ENOTEMPTY       39      // dossier pas vide
#define ENOTSOCK        88      // pas une socket
#define EMSGSIZE        90      // message trop long
#define EPROTONOSUPPORT 93      // protocole inconnu
#define EAFNOSUPPORT    97      // famille d'adresses inconnue (seulement AF_INET)
#define EADDRINUSE      98      // adresse déjà prise
#define EADDRNOTAVAIL   99      // adresse qui n'est pas à nous
#define ENETDOWN       100      // réseau éteint
#define ENETUNREACH    101      // réseau injoignable
#define ECONNRESET     104      // l'autre a coupé
#define EISCONN        106      // déjà connectée
#define ENOTCONN       107      // pas connectée
#define ETIMEDOUT      110      // rien n'est venu à temps
#define ECONNREFUSED   111      // connexion refusée
#define EHOSTUNREACH   113      // ordinateur injoignable
#define EUNKNOWNHOST   200      // à denyx : ce nom n'a pas d'adresse (DNS)

#endif
