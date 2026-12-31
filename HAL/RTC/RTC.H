#pragma once
#include "TYPES.H"

typedef struct {
    u8 second;
    u8 minute;
    u8 hour;
    u8 day;
    u8 month;
    u16 year;
} rtc_time_t;

int rtc_read(rtc_time_t *time);
void rtc_format(const rtc_time_t *time, char *out, u32 max);
