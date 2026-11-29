#include "drivers/cmos.h"
#include "kernel/ports.h"
#include "drivers/serial.h"
#include <stddef.h>

uint8_t cmos_read_register(uint8_t reg) {
    outb(CMOS_ADDRESS, reg | 0x80);
    asm volatile("nop; nop; nop; nop;");
    uint8_t data = inb(CMOS_DATA);
    return data;
}

void cmos_write_register(uint8_t reg, uint8_t value) {
    outb(CMOS_ADDRESS, reg);
    asm volatile("nop; nop; nop; nop;");
    outb(CMOS_DATA, value);
}

uint8_t cmos_is_updating(void) {
    return cmos_read_register(CMOS_REG_STATUS_A) & CMOS_UIP;
}

void cmos_wait_for_update(void) {
    while (cmos_is_updating());
}

uint8_t cmos_bcd_to_binary(uint8_t bcd) {
    return (bcd & 0x0F) + ((bcd >> 4) * 10);
}

void cmos_read_datetime(rtc_datetime_t* datetime) {
    if (!datetime) return;    
    cmos_wait_for_update();
    uint8_t reg_b = cmos_read_register(CMOS_REG_STATUS_B);
    
    uint8_t seconds = cmos_read_register(CMOS_REG_SECONDS);
    uint8_t minutes = cmos_read_register(CMOS_REG_MINUTES);
    uint8_t hours = cmos_read_register(CMOS_REG_HOURS);
    uint8_t weekday = cmos_read_register(CMOS_REG_WEEKDAY);
    uint8_t day = cmos_read_register(CMOS_REG_DAY);
    uint8_t month = cmos_read_register(CMOS_REG_MONTH);
    uint8_t year = cmos_read_register(CMOS_REG_YEAR);
    uint8_t century = 0;
    
    uint8_t century_reg = cmos_read_register(CMOS_REG_CENTURY);
    if (century_reg != 0xFF && century_reg != 0x00) {
        century = century_reg;
    } else {
        century = 20;
    }
    
    uint8_t is_24h = (reg_b & 0x02) ? 1 : 0;
    uint8_t is_pm = 0;
    
    if (!is_24h && (hours & 0x80)) {
        is_pm = 1;
        hours &= 0x7F;
    }
    
    if (!(reg_b & 0x04)) {
        seconds = cmos_bcd_to_binary(seconds);
        minutes = cmos_bcd_to_binary(minutes);
        hours = cmos_bcd_to_binary(hours);
        day = cmos_bcd_to_binary(day);
        month = cmos_bcd_to_binary(month);
        year = cmos_bcd_to_binary(year);
        if (century != 0 && century != 20) {
            century = cmos_bcd_to_binary(century);
        }
    }
    
    uint16_t full_year;
    if (century > 0) {
        full_year = century * 100 + year;
    } else {
        if (year >= 80) {
            full_year = 1900 + year;
        } else {
            full_year = 2000 + year;
        }
    }
    
    datetime->seconds = seconds;
    datetime->minutes = minutes;
    datetime->hours = hours;
    datetime->weekday = weekday;
    datetime->day = day;
    datetime->month = month;
    datetime->year = full_year;
    datetime->is_pm = is_pm;
    datetime->is_24h = is_24h;
    
    if (!is_24h && is_pm && hours < 12) {
        datetime->hours = hours + 12;
    } else if (!is_24h && !is_pm && hours == 12) {
        datetime->hours = 0;
    }
}

uint32_t cmos_get_seconds_since_midnight(void) {
    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);
    return datetime.hours * 3600 + datetime.minutes * 60 + datetime.seconds;
}

char* cmos_get_weekday_string(uint8_t weekday) {
    static char* weekdays[] = {
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
    };
    
    if (weekday >= 1 && weekday <= 7) {
        return weekdays[weekday - 1];
    }
    return "???";
}

uint32_t cmos_get_timestamp(void) {
    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);
    
    uint32_t days = datetime.day - 1;
    
    static uint8_t days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (uint8_t m = 1; m < datetime.month; m++) {
        days += days_in_month[m - 1];
    }
    
    uint32_t years = datetime.year - 2000;
    
    days += years * 365;
    
    return days * 86400 + datetime.hours * 3600 + datetime.minutes * 60 + datetime.seconds;
}

void cmos_init(void) {
    serial_puts("[CMOS] RTC Driver initialized\n");
    
    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);
    
    serial_puts("[CMOS] Current RTC datetime: ");
    if (datetime.hours < 10) serial_puts("0");
    serial_puts_num(datetime.hours);
    serial_puts(":");
    if (datetime.minutes < 10) serial_puts("0");
    serial_puts_num(datetime.minutes);
    serial_puts(":");
    if (datetime.seconds < 10) serial_puts("0");
    serial_puts_num(datetime.seconds);
    serial_puts(" ");
    serial_puts(cmos_get_weekday_string(datetime.weekday));
    serial_puts(" ");
    if (datetime.day < 10) serial_puts("0");
    serial_puts_num(datetime.day);
    serial_puts(".");
    if (datetime.month < 10) serial_puts("0");
    serial_puts_num(datetime.month);
    serial_puts(".");
    serial_puts_num(datetime.year);
    
    if (!datetime.is_24h) {
        serial_puts(datetime.is_pm ? " PM" : " AM");
    }
    serial_puts("\n");
}