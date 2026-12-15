#pragma once

#include <stdint.h>

// Monotonic milliseconds since boot (esp_timer), independent of NTP and millis() rollover.
// The engine holds its critical section for all access to this small state machine.
struct HcpLink {
    static constexpr uint32_t COMMAND_MS = 500;
    static constexpr uint32_t STATUS_MS = 2000;
    static constexpr uint32_t RECOVERY_MS = 10000;
    static constexpr uint32_t RETRY_MS = 60000;

    uint64_t lastByte = 0, lastFrame = 0, lastStatus = 0, lastPoll = 0, lastScan = 0;
    uint64_t lastRecovery = 0, startedAt = 0;
    uint32_t crcErrors = 0, malformed = 0, recoveries = 0, expired = 0, rejected = 0;

    static bool recent(uint64_t now, uint64_t at, uint32_t limit) {
        return at && now - at < limit;
    }

    bool statusFresh(uint64_t now) const { return recent(now, lastStatus, STATUS_MS); }
    bool ready(uint64_t now) const {
        return statusFresh(now) && recent(now, lastPoll, COMMAND_MS);
    }

    const char *health(uint64_t now) const {
        if (ready(now)) return "ok";
        if (!recent(now, lastByte, STATUS_MS)) return "no_rx";
        if (!recent(now, lastFrame, STATUS_MS)) return "no_frame";
        return statusFresh(now) ? "no_poll" : "no_status";
    }

    bool recoverIfDue(uint64_t now) {
        if (now - startedAt < RECOVERY_MS || recent(now, lastRecovery, RETRY_MS)) return false;
        if (recent(now, lastStatus, RECOVERY_MS) && recent(now, lastPoll, RECOVERY_MS)) return false;
        lastRecovery = now;
        ++recoveries;
        return true;
    }
};

// A command belongs to one uninterrupted polling session. Never replay it after
// a gap, even if the first poll after the gap precedes the next watchdog tick.
template <typename Command>
struct HcpSlot {
    const Command *pending = nullptr;
    uint64_t queuedAt = 0, pressedAt = 0;
    float target = 0;

    void expire(HcpLink &link, uint64_t now) {
        if (link.ready(now) && (!pending || now - queuedAt < HcpLink::COMMAND_MS)) return;
        if (pending) ++link.expired;
        pending = nullptr;
        pressedAt = 0;
        target = 0;
    }

    bool enqueue(HcpLink &link, uint64_t now, const Command *command, float position, bool light) {
        expire(link, now);
        if (!link.ready(now) || pending) {
            ++link.rejected;
            return false;
        }
        pending = command;
        queuedAt = now;
        if (!light) target = position;
        return true;
    }

    const Command *poll(HcpLink &link, uint64_t now, bool &release) {
        expire(link, now);
        link.lastPoll = now;
        const Command *cmd = pending;
        release = false;
        if (cmd) {
            if (!pressedAt) pressedAt = now;
            if (now - pressedAt >= 100) {
                release = true;
                pending = nullptr;
                pressedAt = 0;
            }
        }
        return cmd;
    }
};
