#include "RTC.H"
#include "IO.H"
#include "STDIO.H"

#define CMOS_ADDR 0x70
#define CMOS_DATA 0x71

#define CMOS_SECONDS 0x00
#define CMOS_MINUTES 0x02
#define CMOS_HOURS   0x04
#define CMOS_DAY     0x07
#define CMOS_MONTH   0x08
#define CMOS_YEAR    0x09
#define CMOS_STATUS_A 0x0A
#define CMOS_STATUS_B 0x0B
#define CMOS_CENTURY  0x32

static u8 cmos_read(u8 reg) {
    outb(CMOS_ADDR, reg);
    return inb(CMOS_DATA);
}

static int update_in_progress(void) {
    return (cmos_read(CMOS_STATUS_A) & 0x80) != 0;
}

static u8 bcd_to_bin(u8 value) {
    return (u8)(((value >> 4) * 10) + (value & 0x0F));
}

int rtc_read(rtc_time_t *time) {
    if (!time) return -1;
    while (update_in_progress()) { }

    u8 seconds = cmos_read(CMOS_SECONDS);
    u8 minutes = cmos_read(CMOS_MINUTES);
    u8 hours   = cmos_read(CMOS_HOURS);
    u8 day     = cmos_read(CMOS_DAY);
    u8 month   = cmos_read(CMOS_MONTH);
    u8 year    = cmos_read(CMOS_YEAR);
    u8 century = cmos_read(CMOS_CENTURY);
    u8 status_b = cmos_read(CMOS_STATUS_B);

    int binary = (status_b & 0x04) != 0;
    int hour_24 = (status_b & 0x02) != 0;

    seconds = binary ? seconds : bcd_to_bin(seconds);
    minutes = binary ? minutes : bcd_to_bin(minutes);
    day     = binary ? day : bcd_to_bin(day);
    month   = binary ? month : bcd_to_bin(month);
    year    = binary ? year : bcd_to_bin(year);
    century = binary ? century : bcd_to_bin(century);

    u8 hour_raw = hours;
    int pm = (hour_raw & 0x80) != 0;
    u8 hour_value = hour_raw & 0x7F;
    hour_value = binary ? hour_value : bcd_to_bin(hour_value);

    if (hour_24) {
        hours = hour_value;
    } else {
        u8 hour12 = hour_value;
        if (hour12 == 12) hours = pm ? 12 : 0;
        else hours = pm ? (u8)(hour12 + 12) : hour12;
    }

    u16 full_year = (u16)year;
    if (century != 0) full_year = (u16)(century * 100 + year);
    else full_year = (u16)(year < 70 ? 2000 + year : 1900 + year);

    time->second = seconds;
    time->minute = minutes;
    time->hour = hours;
    time->day = day;
    time->month = month;
    time->year = full_year;
    return 0;
}

void rtc_format(const rtc_time_t *time, char *out, u32 max) {
    if (!out || max == 0) return;
    if (!time) { out[0] = 0; return; }

    snprintf(out, (u64)max, "%04u-%02u-%02u %02u:%02u:%02u",
             (unsigned)time->year, (unsigned)time->month, (unsigned)time->day,
             (unsigned)time->hour, (unsigned)time->minute, (unsigned)time->second);
}
