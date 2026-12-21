// kernel/drivers/rtc.c : la date et l'heure
//
// Une petite horloge à pile (RTC) compte même quand le PC est éteint. On la lit
// par deux ports : le numéro de la case, puis sa valeur. Ensuite, le timer du
// noyau suffit pour savoir combien de temps a passé.
#include "drivers/rtc.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/timer.h"
#include "lib/string.h"

#define PORT_INDEX  0x70
#define PORT_DATA   0x71
enum { SECONDS = 0, MINUTES = 2, HOURS = 4, DAY = 7, MONTH = 8, YEAR = 9,
       STATUS_A = 10, STATUS_B = 11 };
#define UPDATING    0x80                // l'heure est en train de changer
#define BINARY      0x04                // sinon 59 est écrit 0x59
#define HOURS_24    0x02
#define AFTERNOON   0x80

static uint64_t at_start;               // l'heure quand timer_ticks() valait 0

static uint8_t read(uint8_t n)
{
    outb(PORT_INDEX, n);
    return inb(PORT_DATA);
}

static void read_all(uint8_t v[6])
{
    static const uint8_t cells[6] = { SECONDS, MINUTES, HOURS, DAY, MONTH, YEAR };
    for (int i = 0; i < 1000000 && read(STATUS_A) & UPDATING; i++)
        cpu_pause();
    for (int i = 0; i < 6; i++)
        v[i] = read(cells[i]);
}

// Jours entre le 1er janvier 1970 et cette date. On fait commencer l'année en
// mars : le 29 février tombe ainsi à la fin.
static uint64_t days_since_1970(uint64_t year, uint64_t month, uint64_t day)
{
    if (month < 3)
        year--, month += 12;
    return year * 365 + year / 4 - year / 100 + year / 400
         + (153 * (month - 3) + 2) / 5 + day - 1 - 719468;
}

void rtc_init(void)
{
    // Deux lectures identiques : l'heure n'a pas changé au milieu
    uint8_t v[6], again[6];
    int tries = 0;
    do {
        read_all(v);
        read_all(again);
    } while (!memory_equal(v, again, sizeof(v)) && ++tries < 10);

    uint8_t status = read(STATUS_B);
    int afternoon = !(status & HOURS_24) && v[2] & AFTERNOON;
    if (!(status & HOURS_24))
        v[2] &= 0x7F;
    if (!(status & BINARY))
        for (int i = 0; i < 6; i++)
            v[i] = (uint8_t)((v[i] >> 4) * 10 + (v[i] & 15));
    if (!(status & HOURS_24))           // 12 h = midi ou minuit
        v[2] = (uint8_t)(v[2] % 12 + (afternoon ? 12 : 0));
    if (v[4] < 1 || v[4] > 12 || v[3] < 1 || v[3] > 31)
        return;                         // pile vide : rester en 1970
    uint64_t seconds = days_since_1970(2000u + v[5], v[4], v[3]) * 86400
                     + v[2] * 3600u + v[1] * 60u + v[0];
    at_start = seconds - timer_ticks() / TIMER_HZ;
}

uint32_t time_now(void)
{
    return (uint32_t)(at_start + timer_ticks() / TIMER_HZ);
}
