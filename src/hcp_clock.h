#pragma once

#include "hcp_calendar.h"

// One read at a time. Retain the previous timestamp and its age on failure.
struct HcpClock {
    enum class Phase : uint8_t { Idle, Queued, Waiting, Done, Failed };
    Phase phase = Phase::Idle;
    uint64_t startedAt = 0, receivedAt = 0;
    uint32_t packed = 0;
    uint8_t nextCounter = 0;

    bool reading() const { return phase == Phase::Queued || phase == Phase::Waiting; }
    const char *state() const {
        if (reading()) return "reading";
        if (phase == Phase::Failed) return "failed";
        return receivedAt ? "done" : "idle";
    }

    void start(uint64_t now) {
        phase = Phase::Queued;
        startedAt = now;
    }

    void interrupt() {
        if (reading()) phase = Phase::Failed;
    }

    void tick(uint64_t now) {
        if (reading() && now - startedAt >= 400) interrupt();
    }

    uint16_t request(uint8_t counter, uint64_t now) {
        tick(now);
        if (phase != Phase::Queued) return 0;
        nextCounter = (counter + 1) & 0x7f;
        phase = Phase::Waiting;
        return 0x0800;
    }

    // Only accept the matching FC17 transfer immediately following our poll.
    void observe(const uint8_t *p, uint64_t now) {
        tick(now);
        if (phase != Phase::Waiting || (p[11] & 0x7f) != nextCounter ||
            p[5] != 2 || p[9] != 4 || p[12] != 4 || p[13] != 0x0b || p[14] != 8)
            return interrupt();
        const auto value = HcpCalendar::decode(p + 15);
        if (!HcpCalendar::valid(value)) return interrupt();
        packed = value;
        receivedAt = now;
        phase = Phase::Done;
    }
};
