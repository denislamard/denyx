// time.h : l'heure et les dates
//
// time() donne les secondes depuis le 1er janvier 1970 à minuit, en UTC. localtime en
// fait une date dans le fuseau de la variable TZ, écrite comme sous Unix :
//   TZ=CET-1CEST   le nom du fuseau, les heures à AJOUTER pour obtenir l'heure UTC
//                  (donc -1 pour la France), puis le nom de l'heure d'été
// L'heure d'été suit la règle européenne : du dernier dimanche de mars au dernier
// dimanche d'octobre. Sans TZ, c'est UTC.
#ifndef _TIME_H
#define _TIME_H

#include <stddef.h>
#include <sys/types.h>

struct tm {
    int tm_sec, tm_min, tm_hour;        // de 0 à 59, et de 0 à 23
    int tm_mday;                        // le jour du mois, de 1 à 31
    int tm_mon;                         // le mois, de 0 (janvier) à 11
    int tm_year;                        // l'année moins 1900
    int tm_wday;                        // 0 = dimanche
    int tm_yday;                        // de 0 (1er janvier) à 365
    int tm_isdst;                       // 1 : heure d'été
    long tm_gmtoff;                     // secondes à ajouter à UTC
    const char *tm_zone;                // « CEST »
};

struct timespec {
    time_t tv_sec;
    long tv_nsec;                       // nanosecondes
};

#define CLOCK_REALTIME  0               // la date et l'heure
#define CLOCK_MONOTONIC 1               // depuis le démarrage, pour mesurer une durée
#define CLOCKS_PER_SEC  1000000L

time_t time(time_t *t);                 // t peut être 0
struct tm *gmtime(const time_t *t);     // en UTC ; le résultat est écrasé au prochain appel
struct tm *localtime(const time_t *t);  // dans le fuseau de TZ
struct tm *gmtime_r(const time_t *t, struct tm *d);
struct tm *localtime_r(const time_t *t, struct tm *d);
void tzset(void);                       // relit TZ (localtime le fait déjà à chaque fois)
extern char *tzname[2];                 // les noms du fuseau : hiver, été
time_t mktime(struct tm *d);            // l'inverse de localtime ; corrige les champs
time_t timegm(struct tm *d);            // l'inverse de gmtime
double difftime(time_t end, time_t start);
// Écrit la date selon `format` : %Y %m %d %H %M %S, %a %A %b %B (noms anglais), %y %e
// %j %p %I %Z %z %s %u %w, %F (%Y-%m-%d) %T (%H:%M:%S) %D %R %c %x %X, %n %t %%.
// Renvoie la longueur, ou 0 si la place manque.
size_t strftime(char *text, size_t size, const char *format, const struct tm *d);
// La date en anglais, dans la forme de la norme : « Tue Dec 22 10:24:46 2026\n ».
// Le résultat est écrasé au prochain appel. ctime(&t) = asctime(localtime(&t)).
char *asctime(const struct tm *d);
char *ctime(const time_t *t);
int clock_gettime(int clock, struct timespec *t);
int nanosleep(const struct timespec *duration, struct timespec *rest);
clock_t clock(void);                    // le temps depuis le démarrage, en CLOCKS_PER_SEC

#endif
