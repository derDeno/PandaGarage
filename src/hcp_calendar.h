#pragma once

#include <stdint.h>
#include <stdio.h>

// B6 calendar shared by the drive clock and fault history. No time zone on the wire.
namespace HcpCalendar {
    inline uint32_t decode(const uint8_t *p) {
        return p[0] | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }

    inline bool valid(uint32_t packed) {
        const unsigned year = 2000 + (packed >> 20);
        const unsigned month = (packed >> 16) & 15, day = (packed >> 11) & 31;
        if (year > 2099 || !month || month > 12 || !day ||
            (packed & 31) > 23 || ((packed >> 5) & 63) > 59) return false;
        constexpr uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
        return day <= unsigned(days[month - 1]) + (month == 2 && year % 4 == 0);
    }

    inline bool format(uint32_t packed, char (&date)[17]) {
        if (!valid(packed)) return false;
        const unsigned word = packed;
        snprintf(date, sizeof(date), "%04u-%02u-%02uT%02u:%02u",
                 2000 + (word >> 20), (word >> 16) & 15, (word >> 11) & 31,
                 word & 31, (word >> 5) & 63);
        return true;
    }
}
