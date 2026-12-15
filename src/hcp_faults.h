#pragma once

#include <stdint.h>
#include <stdio.h>

// B6 history. Manual reads run from 0 to 9, passive app bursts from 9 to 0.
// Only one writer may fill the staging buffer. Publish only complete snapshots.
struct HcpFaults {
    static constexpr uint8_t SLOTS = 10;
    struct Entry {
        uint32_t packed;
        uint8_t code, detail;

        bool empty() const { return !code && !detail && !packed; }

        bool formatDate(char (&date)[17]) const {
            if (!validDate()) return false;
            const unsigned word = packed;
            snprintf(date, sizeof(date), "%04u-%02u-%02uT%02u:%02u",
                     2000 + (word >> 20), (word >> 16) & 15, (word >> 11) & 31,
                     word & 31, (word >> 5) & 63);
            return true;
        }

        // Minute bits precede hours on the wire. Compare calendar minutes,
        // keeping invalid dates behind every valid date as in the WebUI.
        uint32_t sortKey() const {
            if (!validDate()) return 0;
            return (packed >> 11) * 1440u + (packed & 31) * 60u + ((packed >> 5) & 63);
        }

        bool validDate() const {
            const unsigned year = 2000 + (packed >> 20);
            const unsigned month = (packed >> 16) & 15, day = (packed >> 11) & 31;
            if (year > 2099 || !month || month > 12 || !day ||
                (packed & 31) > 23 || ((packed >> 5) & 63) > 59) return false;
            constexpr uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
            return day <= unsigned(days[month - 1]) + (month == 2 && year % 4 == 0);
        }
    };
    struct Snapshot {
        Entry rows[SLOTS] = {};
        uint64_t receivedAt = 0;

        Entry latest() const {
            Entry best = {};
            uint32_t bestKey = 0;
            for (const auto &row : rows) {
                if (row.empty()) continue;
                const uint32_t key = row.sortKey();
                if (best.empty() || key > bestKey) {
                    best = row; // lower slot wins a tie
                    bestKey = key;
                }
            }
            return best;
        }
    } complete;

    enum class Phase : uint8_t { Idle, Reading, Done, Failed };
    Phase phase = Phase::Idle;
    uint8_t received = 0;

    bool reading() const { return phase == Phase::Reading; }
    const char *state() const {
        switch (phase) {
            case Phase::Reading: return "reading";
            case Phase::Done: return "done";
            case Phase::Failed: return "failed";
            default: return "idle";
        }
    }

    bool available(uint64_t now) const {
        return !reading() && (expected == SLOTS || now - previous >= 1000);
    }

    void start(uint64_t now) {
        expected = SLOTS;
        received = 0;
        waiting = false;
        phase = Phase::Reading;
        stepAt = now;
    }

    void interrupt() {
        expected = SLOTS;
        if (reading()) phase = Phase::Failed;
    }

    void tick(uint64_t now) {
        if (reading() && now - stepAt >= 400) interrupt();
    }

    // Only on a normal empty poll, after commands and identity checks.
    uint16_t request(uint8_t counter, uint64_t now) {
        tick(now);
        if (!reading() || waiting) return 0;
        waiting = true;
        nextCounter = (counter + 1) & 0x7f;
        stepAt = now;
        return 0x0100 | received;
    }

    // Only called for validated, addressed FC17 transfers.
    void observe(const uint8_t *p, uint64_t now) {
        tick(now);
        const bool record = p[12] == 4 && p[13] == 3 && p[5] == 2 &&
                            p[9] == 8 && p[14] < SLOTS;
        if (reading()) {
            if (record && waiting && p[14] == received && (p[11] & 0x7f) == nextCounter) {
                store(p);
                waiting = false;
                stepAt = now;
                if (++received == SLOTS) publish(now);
                return;
            }
            // No retries or guessing when the drive responds out of sequence.
            // A new app burst starting at 9 may still be captured below.
            interrupt();
        }
        if (p[12] != 4 || p[13] != 3) return;
        if (!record) return interrupt();
        const uint8_t slot = p[14];
        if (slot != SLOTS - 1 && (slot != expected || now - previous >= 1000))
            return interrupt();
        previous = now;
        store(p);
        if (slot) expected = slot - 1;
        else publish(now);
    }

  private:
    void store(const uint8_t *p) {
        const uint32_t packed = p[23] | (uint32_t(p[24]) << 8) |
                                (uint32_t(p[25]) << 16) | (uint32_t(p[26]) << 24);
        incoming.rows[p[14]] = {packed, p[15], p[16]};
    }

    void publish(uint64_t now) {
        incoming.receivedAt = now;
        complete = incoming;
        expected = SLOTS;
        phase = Phase::Done;
        received = SLOTS;
    }

    Snapshot incoming;
    uint64_t stepAt = 0;
    uint8_t nextCounter = 0;
    bool waiting = false;
    uint64_t previous = 0;
    uint8_t expected = SLOTS;
};
