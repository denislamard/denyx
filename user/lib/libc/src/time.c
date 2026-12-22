// libc/src/time.c : l'heure, les dates, et attendre
#include "libc.h"
#include <sys/time.h>
#include <time.h>

#define DAY 86400

time_t time(time_t *t)
{
    time_t now = syscall(SYS_TIME, 0, 0, 0);
    if (t)
        *t = now;
    return now;
}

int clock_gettime(int clock, struct timespec *t)
{
    long us = clock_us();
    if (clock == CLOCK_REALTIME) {
        t->tv_sec = time(0);            // le noyau ne donne que les secondes
        t->tv_nsec = us % 1000000 * 1000;
    } else if (clock == CLOCK_MONOTONIC) {
        t->tv_sec = us / 1000000;
        t->tv_nsec = us % 1000000 * 1000;
    } else
        return (int)libc_fail(EINVAL);
    return 0;
}

int gettimeofday(struct timeval *t, void *zone)
{
    (void)zone;
    struct timespec s;
    clock_gettime(CLOCK_REALTIME, &s);
    t->tv_sec = s.tv_sec;
    t->tv_usec = s.tv_nsec / 1000;
    return 0;
}

clock_t clock(void) { return clock_us(); }
double difftime(time_t end, time_t start) { return (double)(end - start); }

int nanosleep(const struct timespec *duration, struct timespec *rest)
{
    long start = clock_us();
    long ms = duration->tv_sec * 1000 + (duration->tv_nsec + 999999) / 1000000;
    int result = sleep_ms(ms);
    if (result < 0 && rest) {
        long left = ms * 1000 - (clock_us() - start);
        left = left < 0 ? 0 : left;
        rest->tv_sec = left / 1000000;
        rest->tv_nsec = left % 1000000 * 1000;
    }
    return result;
}

// ── Des secondes à une date, et retour ──
static long days_since_1970(long year, long month, long day)    // month de 1 à 12
{
    // L'année commence ici en mars : le 29 février tombe ainsi à la fin
    if (month < 3)
        year--, month += 12;
    return year * 365 + year / 4 - year / 100 + year / 400
         + (153 * (month - 3) + 2) / 5 + day - 1 - 719468;
}

static int week_day(long days)
{
    long d = (days + 4) % 7;            // le 1er janvier 1970 était un jeudi
    return (int)(d < 0 ? d + 7 : d);
}

struct tm *gmtime_r(const time_t *t, struct tm *d)
{
    long seconds = *t, days = seconds / DAY, rest = seconds % DAY;
    if (rest < 0)
        rest += DAY, days--;
    memset(d, 0, sizeof(*d));
    d->tm_hour = (int)(rest / 3600);
    d->tm_min = (int)(rest / 60 % 60);
    d->tm_sec = (int)(rest % 60);
    d->tm_wday = week_day(days);
    long year = 1970 + days / 366 - (days < 0);     // au pire en dessous
    while (days_since_1970(year + 1, 1, 1) <= days)
        year++;
    int month = 12;
    while (days_since_1970(year, month, 1) > days)
        month--;
    d->tm_year = (int)(year - 1900);
    d->tm_mon = month - 1;
    d->tm_mday = (int)(days - days_since_1970(year, month, 1)) + 1;
    d->tm_yday = (int)(days - days_since_1970(year, 1, 1));
    d->tm_zone = "UTC";
    return d;
}

struct tm *gmtime(const time_t *t)
{
    static struct tm d;
    return gmtime_r(t, &d);
}

time_t timegm(struct tm *d)
{
    // Les champs peuvent déborder (le 32 janvier...) : on les ramène d'abord
    long month = d->tm_mon, year = d->tm_year + 1900L + month / 12;
    month %= 12;
    if (month < 0)
        month += 12, year--;
    time_t t = days_since_1970(year, month + 1, 1) * DAY + (d->tm_mday - 1L) * DAY
             + d->tm_hour * 3600L + d->tm_min * 60L + d->tm_sec;
    gmtime_r(&t, d);
    return t;
}

// ── Le fuseau, d'après TZ ──
struct zone {
    char winter[8], summer[8];
    long offset;                        // secondes à ajouter à UTC, en hiver
};

static const char *copy_name(const char *s, char name[8])
{
    int n = 0;
    for (; (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z'); s++)
        if (n < 7)
            name[n++] = *s;
    name[n] = 0;
    return s;
}

// TZ=CET-1CEST : le nom, les heures à AJOUTER pour obtenir l'heure UTC, l'heure d'été
static void read_zone(struct zone *z)
{
    const char *s = getenv("TZ");
    memset(z, 0, sizeof(*z));
    memcpy(z->winter, "UTC", 4);
    if (!s || !*s)
        return;
    s = copy_name(s, z->winter);
    int negative = *s == '-';
    long hours = 0;
    s += negative || *s == '+';
    for (; *s >= '0' && *s <= '9' && hours < 24; s++)
        hours = hours * 10 + *s - '0';
    z->offset = (negative ? hours : -hours) * 3600;
    copy_name(s, z->summer);
}

// 1 h UTC le dernier dimanche du mois : toute l'Europe change d'heure à cet instant
static long last_sunday(long year, int month)
{
    long day = days_since_1970(year, month, 31);
    return (day - week_day(day)) * DAY + 3600;
}

static int is_summer(const struct zone *z, time_t utc)
{
    struct tm d;
    gmtime_r(&utc, &d);
    long year = d.tm_year + 1900L;
    return *z->summer && utc >= last_sunday(year, 3) && utc < last_sunday(year, 10);
}

struct tm *localtime_r(const time_t *t, struct tm *d)
{
    static char names[2][8];            // tm_zone doit rester valable après
    struct zone z;
    read_zone(&z);
    int summer = is_summer(&z, *t);
    time_t local = *t + z.offset + summer * 3600;
    gmtime_r(&local, d);
    d->tm_isdst = summer;
    d->tm_gmtoff = z.offset + summer * 3600;
    memcpy(names[summer], summer ? z.summer : z.winter, 8);
    d->tm_zone = names[summer];
    return d;
}

static char winter_name[8] = "UTC", summer_name[8];
char *tzname[2] = { winter_name, summer_name };

void tzset(void)
{
    struct zone z;
    read_zone(&z);
    memcpy(winter_name, z.winter, 8);
    memcpy(summer_name, z.summer, 8);
}

struct tm *localtime(const time_t *t)
{
    static struct tm d;
    return localtime_r(t, &d);
}

time_t mktime(struct tm *d)
{
    struct zone z;
    read_zone(&z);
    struct tm copy = *d;
    time_t t = timegm(&copy) - z.offset;
    if (is_summer(&z, t - 3600))        // en été, une heure de plus à retirer
        t -= 3600;
    localtime_r(&t, d);
    return t;
}

// ── Écrire une date ──
static const char *const day_names[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};
static const char *const month_names[] = {
    "January", "February", "March", "April", "May", "June", "July", "August",
    "September", "October", "November", "December",
};

struct text {
    char *s;
    size_t size, length;
};

static void add(struct text *t, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++, t->length++)
        if (t->length + 1 < t->size)
            t->s[t->length] = s[i];
}

static void add_format(struct text *t, const char *format, const struct tm *d);

static void add_number(struct text *t, long v, int width, char fill)
{
    char digits[24];
    int n = snprintf(digits, sizeof(digits), fill == '0' ? "%0*ld" : "%*ld", width, v);
    add(t, digits, (size_t)n);
}

static void add_one(struct text *t, char c, const struct tm *d)
{
    int hour12 = d->tm_hour % 12 ? d->tm_hour % 12 : 12;
    switch (c) {
    case 'Y': add_number(t, d->tm_year + 1900L, 0, ' '); break;
    case 'y': add_number(t, (d->tm_year + 1900L) % 100, 2, '0'); break;
    case 'C': add_number(t, (d->tm_year + 1900L) / 100, 2, '0'); break;
    case 'm': add_number(t, d->tm_mon + 1, 2, '0'); break;
    case 'd': add_number(t, d->tm_mday, 2, '0'); break;
    case 'e': add_number(t, d->tm_mday, 2, ' '); break;
    case 'H': add_number(t, d->tm_hour, 2, '0'); break;
    case 'I': add_number(t, hour12, 2, '0'); break;
    case 'M': add_number(t, d->tm_min, 2, '0'); break;
    case 'S': add_number(t, d->tm_sec, 2, '0'); break;
    case 'j': add_number(t, d->tm_yday + 1, 3, '0'); break;
    case 'u': add_number(t, d->tm_wday ? d->tm_wday : 7, 0, ' '); break;
    case 'w': add_number(t, d->tm_wday, 0, ' '); break;
    case 'p': add(t, d->tm_hour < 12 ? "AM" : "PM", 2); break;
    case 'a': add(t, day_names[d->tm_wday % 7], 3); break;
    case 'A': add(t, day_names[d->tm_wday % 7], strlen(day_names[d->tm_wday % 7])); break;
    case 'b': case 'h': add(t, month_names[d->tm_mon % 12], 3); break;
    case 'B': add(t, month_names[d->tm_mon % 12], strlen(month_names[d->tm_mon % 12])); break;
    case 'Z': if (d->tm_zone) add(t, d->tm_zone, strlen(d->tm_zone)); break;
    case 'z': {
        long minutes = d->tm_gmtoff / 60;
        add(t, minutes < 0 ? "-" : "+", 1);
        minutes = minutes < 0 ? -minutes : minutes;
        add_number(t, minutes / 60 * 100 + minutes % 60, 4, '0');
        break;
    }
    case 's': {
        struct tm copy = *d;
        add_number(t, timegm(&copy) - d->tm_gmtoff, 0, ' ');
        break;
    }
    case 'F': add_format(t, "%Y-%m-%d", d); break;
    case 'T': add_format(t, "%H:%M:%S", d); break;
    case 'R': add_format(t, "%H:%M", d); break;
    case 'D': add_format(t, "%m/%d/%y", d); break;
    case 'c': add_format(t, "%a %b %e %H:%M:%S %Y", d); break;
    case 'x': add_format(t, "%m/%d/%y", d); break;
    case 'X': add_format(t, "%H:%M:%S", d); break;
    case 'n': add(t, "\n", 1); break;
    case 't': add(t, "\t", 1); break;
    default: add(t, "%", 1); add(t, &c, 1);
    }
}

static void add_format(struct text *t, const char *f, const struct tm *d)
{
    for (; *f; f++)
        if (*f != '%')
            add(t, f, 1);
        else if (*++f == '%')
            add(t, "%", 1);
        else if (*f)
            add_one(t, *f, d);
        else
            break;
}

size_t strftime(char *s, size_t size, const char *format, const struct tm *d)
{
    struct text t = { s, size, 0 };
    add_format(&t, format, d);
    if (t.length >= size)
        return 0;
    s[t.length] = 0;
    return t.length;
}

char *asctime(const struct tm *d)
{
    static char text[64];
    strftime(text, sizeof(text), "%a %b %e %H:%M:%S %Y\n", d);
    return text;
}

char *ctime(const time_t *t)
{
    struct tm *d = localtime(t);
    return d ? asctime(d) : 0;
}
