#pragma once

#include <stdint.h>

// Two indexed 04 09 transfers from the E4 B6. Only publish complete pairs.
struct HcpStatistics {
    struct Snapshot {
        uint32_t doorCycles = 0, operatingHours = 0;
        uint64_t receivedAt = 0;
    } complete;

    enum class Phase : uint8_t { Idle, Cycles, Hours, Done, Failed };
    Phase phase = Phase::Idle;
    uint64_t lastAttempt = 0, stepAt = 0;
    uint32_t stagedCycles = 0;
    uint8_t nextCounter = 0;
    bool waiting = false;

    bool reading() const { return phase == Phase::Cycles || phase == Phase::Hours; }
    const char *state() const {
        if (reading()) return "reading";
        if (phase == Phase::Failed) return "failed";
        return complete.receivedAt ? "done" : "idle";
    }

    void start(uint64_t now) {
        phase = Phase::Cycles;
        lastAttempt = stepAt = now;
        waiting = false;
    }

    void interrupt() {
        if (reading()) phase = Phase::Failed;
        waiting = false;
    }

    void tick(uint64_t now) {
        if (reading() && now - stepAt >= 400) interrupt();
    }

    uint16_t request(uint8_t counter, uint64_t now) {
        tick(now);
        if (!reading() || waiting) return 0;
        waiting = true;
        nextCounter = (counter + 1) & 0x7f;
        stepAt = now;
        // 1105 matched the same cycle reading once. Its meaning is still open.
        return phase == Phase::Cycles ? 0x1103 : 0x1109;
    }

    // Called only for CRC-checked FC17 requests addressed to this accessory.
    void observe(const uint8_t *p, uint64_t now) {
        tick(now);
        if (!reading() || !waiting || (p[11] & 0x7f) != nextCounter ||
            p[5] != 2 || p[9] != 4 || p[12] != 4 || p[13] != 9 ||
            p[14] != (phase == Phase::Cycles ? 3 : 9)) return interrupt();
        const uint32_t value = p[15] | (uint32_t(p[16]) << 8) |
                               (uint32_t(p[17]) << 16) | (uint32_t(p[18]) << 24);
        if (value == UINT32_MAX) return interrupt();
        waiting = false;
        if (phase == Phase::Cycles) {
            stagedCycles = value;
            stepAt = now;
            phase = Phase::Hours;
        } else {
            complete.doorCycles = stagedCycles;
            complete.operatingHours = value;
            complete.receivedAt = now;
            phase = Phase::Done;
        }
    }
};
