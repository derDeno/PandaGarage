#pragma once

#include <stdint.h>

// 8E1: the start bit always has a falling edge. Reconstruct the interval from
// the last falling edge to the end of the stop bit, including the parity bit.
inline uint32_t hcpTailUs(uint8_t lastByte) {
    unsigned parity = 0, previous = 0, edge = 0;
    for (unsigned i = 1; i <= 9; ++i) {
        const unsigned bit = i == 9 ? parity : (lastByte >> (i - 1)) & 1;
        if (previous && !bit) edge = i;
        previous = bit;
        parity ^= bit;
    }
    return ((11 - edge) * 1000000 + 28800) / 57600;
}

struct HcpSample {
    uint32_t second = UINT32_MAX, maxUs = 0;
    uint16_t status = 0, polls = 0, crc = 0, uart = 0, invalid = 0, dropped = 0;
};

struct HcpHistory {
    static constexpr unsigned count = 12;
    HcpSample live[count] = {}, loss[count] = {};
    uint64_t lostAt = 0;
    uint32_t losses = 0;
    bool connected = false;

    HcpSample &tick(uint64_t now, bool ready) {
        const uint32_t sec = now / 1000;
        HcpSample &current = live[sec % count];
        if (current.second != sec) {
            current = HcpSample();
            current.second = sec;
        }
        if (connected && !ready) {
            ++losses;
            lostAt = now;
            for (unsigned i = 0; i < count; ++i)
                loss[i] = live[(sec + 1 + i) % count];
        }
        connected = ready;
        return current;
    }
};

struct HcpTiming {
    uint32_t lastUs = 0, maxUs = 0, over10 = 0, over20 = 0, over50 = 0;
    uint32_t dropped = 0, uartErrors = 0;
    void record(uint32_t us, HcpSample &second) {
        lastUs = us;
        if (us > maxUs) maxUs = us;
        if (us > second.maxUs) second.maxUs = us;
        if (us > 10000) ++over10;
        if (us > 20000) ++over20;
        if (us > 50000) ++over50;
    }
};
