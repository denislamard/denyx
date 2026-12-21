// kernel/drivers/rtc.h : la date et l'heure
#ifndef RTC_H
#define RTC_H

#include <stdint.h>

void rtc_init(void);            // lit l'horloge du PC, une seule fois
// Secondes écoulées depuis le 1er janvier 1970, en temps universel (UTC)
uint32_t time_now(void);

#endif
