#pragma once

#include <string.h>
#include "hcp_frame.h"
#include "hcp_link.h"
#include "hcp_identity.h"
#include "hcp_faults.h"
#include "hcp_clock.h"
#include "hcp_statistics.h"

enum class HcpPause : uint8_t { Idle, Requested, Sent, Confirmed, Timeout, Disabled, Offline };
enum class HcpHint : uint8_t { Unknown, Off, On };

inline const char *pauseName(HcpPause state) {
    switch (state) {
        case HcpPause::Requested: return "requested";
        case HcpPause::Sent: return "sent";
        case HcpPause::Confirmed: return "confirmed";
        case HcpPause::Timeout: return "timeout";
        case HcpPause::Disabled: return "disabled";
        case HcpPause::Offline: return "offline";
        default: return "idle";
    }
}

// One fresh reply per validated read/write. Registers are big endian, CRC is little endian.
struct HcpReply {
    uint8_t bytes[21] = {};
    size_t size = 0;
    bool confirms = false;

    void reg(size_t index, uint16_t value) {
        bytes[3 + index * 2] = value >> 8;
        bytes[4 + index * 2] = value;
    }
    void finish() {
        const uint16_t crc = HcpFrame::checksum(bytes, size - 2);
        bytes[size - 2] = crc;
        bytes[size - 1] = crc >> 8;
    }
};

template <typename Command>
struct HcpSession {
    static constexpr uint32_t STATISTICS_INTERVAL_MS = 5 * 60000UL;
    static constexpr uint32_t CLOCK_INTERVAL_MS = 30 * 60000UL;
    static constexpr uint32_t FAULTS_INTERVAL_MS = 60 * 60000UL;
    static constexpr uint32_t DIAGNOSTIC_GAP_MS = 5000;
    HcpLink link;
    HcpSlot<Command> slot;
    HcpIdentity identity;
    HcpFaults faults;
    HcpClock driveClock;
    HcpStatistics statistics;
    HcpPause pause = HcpPause::Idle;
    bool gateway = false;
    uint8_t address = 2;
    uint16_t flags = 0;
    uint64_t readySince = 0, closedSince = 0;
    bool stationary = false;

    // Both bits have also been observed in normal operation. They carry no fault code.
    bool actuatorHint() const { return (flags & 0x3000) != 0; }

    HcpHint liveHint(uint64_t now) const {
        if (pause != HcpPause::Idle || !link.statusFresh(now)) return HcpHint::Unknown;
        return actuatorHint() ? HcpHint::On : HcpHint::Off;
    }

    bool readingDiagnostics() const { return faults.reading() || driveClock.reading() || statistics.reading(); }

    void interruptDiagnostics() {
        faults.interrupt();
        driveClock.interrupt();
        statistics.interrupt();
    }

    void tick(uint64_t now) {
        slot.expire(link, now);
        faults.tick(now);
        driveClock.tick(now);
        statistics.tick(now);
        if (readingDiagnostics() && !diagnosticBusReady(now)) interruptDiagnostics();
        if (!link.ready(now)) {
            readySince = closedSince = 0;
            interruptDiagnostics();
            identity.interrupted();
        } else if (!readySince) readySince = now;
    }

    bool enqueue(uint64_t now, const Command *command, float position, bool light) {
        if (pause != HcpPause::Idle) {
            ++link.rejected;
            return false;
        }
        if (readingDiagnostics()) interruptDiagnostics();
        return slot.enqueue(link, now, command, position, light);
    }

    bool canReadIdentity(uint64_t now) const {
        return pause == HcpPause::Idle && stationary && !slot.pending && !slot.target &&
               readySince && now - readySince >= 3000 && link.ready(now);
    }

    bool diagnosticBusReady(uint64_t now) const {
        return canReadIdentity(now) && !identity.wanted && closedSince &&
               now - closedSince >= 3000 && now - link.lastStatus < 200 &&
               now - link.lastPoll < 200;
    }

    bool supportsDiagnostics() const {
        const size_t n = strlen(identity.serial);
        return !gateway && address == 2 && identity.live && identity.version[0] &&
               n >= 2 && strcmp(identity.serial + n - 2, "B6") == 0;
    }

    bool canReadDiagnostics(uint64_t now) const {
        return !driveClock.reading() && !statistics.reading() && supportsDiagnostics() &&
               diagnosticBusReady(now) && faults.available(now);
    }

    bool supportsStatistics() const {
        const size_t n = strlen(identity.serial);
        return supportsDiagnostics() && n >= 9 && strcmp(identity.serial + n - 9, "4510307B6") == 0;
    }

    bool refreshStatistics(uint64_t now) {
        if (!supportsStatistics() || !canReadDiagnostics(now)) return false;
        statistics.start(now);
        return true;
    }

    bool refreshClock(uint64_t now) {
        if (!canReadDiagnostics(now)) return false;
        driveClock.start(now);
        return true;
    }

    bool refreshFaults(uint64_t now) {
        if (!canReadDiagnostics(now)) return false;
        faults.start(now);
        return true;
    }

    // Called by the main loop under the session lock. Re-evaluate eligibility
    // for each group instead of queuing work across a command or a bus pause.
    void scheduleDiagnostics(uint64_t now) {
        if (!closedSince || readingDiagnostics()) return;
        // A manual read also satisfies its interval. Count failed attempts
        // to prevent retries on every loop iteration. A passive list is fresh too.
        const bool totalsDue = closedSince > statistics.lastAttempt ||
            !HcpLink::recent(now, statistics.lastAttempt, STATISTICS_INTERVAL_MS);
        const bool clockDue = !HcpLink::recent(now, driveClock.startedAt, CLOCK_INTERVAL_MS);
        const bool faultsDue = !HcpLink::recent(now, faults.lastRefresh, FAULTS_INTERVAL_MS);
        if (!totalsDue && !clockDue && !faultsDue) return;
        if (HcpLink::recent(now, statistics.lastAttempt, DIAGNOSTIC_GAP_MS) ||
            HcpLink::recent(now, driveClock.startedAt, DIAGNOSTIC_GAP_MS) ||
            HcpLink::recent(now, faults.lastRefresh, DIAGNOSTIC_GAP_MS)) return;
        // Limit unattended queries to the tested E4 B6 profile. Other B6
        // drives retain the existing manual clock and history controls.
        if (!supportsStatistics() || !canReadDiagnostics(now)) return;
        // Priority applies only to automatic reads. The manual endpoints
        // check bus readiness directly and never wait for these timers.
        if (totalsDue) statistics.start(now);
        else if (clockDue) driveClock.start(now);
        else faults.start(now);
    }

    bool refreshIdentity(uint64_t now) {
        if (readingDiagnostics() || identity.wanted || !canReadIdentity(now)) return false;
        statistics = HcpStatistics(); // Do not attribute a previous drive's totals to a new identity.
        identity.restart();
        return true;
    }

    void prepare(uint64_t now, bool enabled) {
        if (pause != HcpPause::Idle) return;
        if (slot.pending) ++link.expired;
        slot = HcpSlot<Command>();
        interruptDiagnostics();
        identity.interrupted();
        pause = !enabled ? HcpPause::Disabled :
                link.ready(now) ? HcpPause::Requested : HcpPause::Offline;
    }

    void onStatus(const uint8_t *p, uint64_t now) {
        link.lastStatus = now;
        if (p[9] || p[10] || p[11] != 0x40) {
            closedSince = 0;
            if (readingDiagnostics()) interruptDiagnostics();
        } else if (!closedSince) closedSince = now;
        flags = (p[19] << 8) | p[20];
        stationary = p[11] == 0 || p[11] == 0x20 || p[11] == 0x40 ||
                     p[11] == 0x80 || p[11] == 0x0a;
    }

    // Only called for frames accepted by HcpFrame::classify, function 0x17.
    void reply(const uint8_t *p, uint64_t now, HcpReply &out) {
        const uint8_t read = p[5], written = p[9], op = p[12], sub = p[13];
        const bool poll = op == 3 && written == 2 && read == 8;
        if (readingDiagnostics() && (!diagnosticBusReady(now) || (poll && (p[13] || p[14]))))
            interruptDiagnostics();
        if (driveClock.reading()) {
            if (!poll) driveClock.observe(p, now);
            else if (driveClock.phase == HcpClock::Phase::Waiting) driveClock.interrupt();
        }
        if (statistics.reading()) {
            if (!poll) statistics.observe(p, now);
            else if (statistics.waiting) statistics.interrupt();
        }
        if (pause == HcpPause::Idle && !poll) faults.observe(p, now);
        out.bytes[0] = address;
        out.bytes[1] = 0x17;
        out.bytes[2] = read * 2;
        out.size = 5 + read * 2;
        out.bytes[3] = p[11];
        out.bytes[5] = op;
        if (poll) {
            out.bytes[6] = 1;
            bool release;
            const auto *cmd = slot.poll(link, now, release);
            if (pause == HcpPause::Requested || pause == HcpPause::Sent || pause == HcpPause::Confirmed) {
                if (pause == HcpPause::Requested) pause = HcpPause::Sent;
                out.bytes[6] = 0x29;
                out.reg(2, address);
            } else if (cmd) {
                out.reg(2, release ? cmd->commandEndPlus2Value : cmd->commandRegPlus2Value);
                out.reg(3, release ? cmd->commandEndPlus3Value : cmd->commandRegPlus3Value);
            } else if (canReadIdentity(now)) {
                if (const auto request = identity.request(now)) {
                    out.bytes[6] = 0x22;
                    out.reg(2, request << 8);
                } else {
                    uint16_t selector;
                    if (statistics.reading()) selector = statistics.request(p[11], now);
                    else if (driveClock.reading()) selector = driveClock.request(p[11], now);
                    else selector = faults.request(p[11], now);
                    if (selector) {
                        out.bytes[6] = 0x22;
                        out.reg(2, selector);
                    }
                }
            }
        } else if (written == 3 && read == 5 && op != 4) {
            // Identify discovery by its register counts as on legacy drives.
            // Transfers can have the same counts and must remain distinct.
            link.lastScan = now;
            out.bytes[6] = gateway ? 0x2e : 0x05;
            out.reg(2, gateway ? 0x0520 : 0x0430);
            out.reg(3, gateway ? 0x0800 : 0x10ff);
            out.reg(4, gateway ? 0 : 0xa845);
        } else if (op == 4 && (sub == 0x19 || sub == 0x0c || sub == 0x0d)) {
            out.bytes[3] &= 0x7f;
            out.bytes[6] = 0xfd;
            if (sub == 0x19) {
                out.confirms = pause == HcpPause::Sent && written >= 3 && p[14] == 0 && p[15] == address;
            } else if (pause == HcpPause::Idle) {
                identity.transfer(p[11], sub, p + 15, 2 * (written - 2), now);
            }
        } else if (gateway) {
            out.bytes[6] = op == 4 ? 0xfe : 4;
        } else {
            out.bytes[4] = 4;
        }
        out.finish();
    }
};
