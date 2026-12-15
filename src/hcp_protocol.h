#pragma once

#include <string.h>
#include "hcp_frame.h"
#include "hcp_link.h"
#include "hcp_identity.h"
#include "hcp_faults.h"

enum class HcpPause : uint8_t { Idle, Requested, Sent, Confirmed, Timeout, Disabled, Offline };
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
    HcpLink link;
    HcpSlot<Command> slot;
    HcpIdentity identity;
    HcpFaults faults;
    HcpPause pause = HcpPause::Idle;
    bool gateway = false;
    uint8_t address = 2;
    uint16_t flags = 0;
    uint64_t readySince = 0, closedSince = 0;
    bool stationary = false;

    void tick(uint64_t now) {
        slot.expire(link, now);
        faults.tick(now);
        if (faults.reading() && !faultBusReady(now)) faults.interrupt();
        if (!link.ready(now)) {
            readySince = closedSince = 0;
            faults.interrupt();
            identity.interrupted();
        } else if (!readySince) readySince = now;
    }

    bool enqueue(uint64_t now, const Command *command, float position, bool light) {
        if (pause != HcpPause::Idle) {
            ++link.rejected;
            return false;
        }
        if (faults.reading()) faults.interrupt();
        return slot.enqueue(link, now, command, position, light);
    }

    bool canReadIdentity(uint64_t now) const {
        return pause == HcpPause::Idle && stationary && !slot.pending && !slot.target &&
               readySince && now - readySince >= 3000 && link.ready(now);
    }

    bool faultBusReady(uint64_t now) const {
        return canReadIdentity(now) && !identity.wanted && closedSince &&
               now - closedSince >= 3000 && now - link.lastStatus < 200 &&
               now - link.lastPoll < 200;
    }

    bool supportsFaultRead() const {
        const size_t n = strlen(identity.serial);
        return !gateway && address == 2 && identity.live && identity.version[0] &&
               n >= 2 && strcmp(identity.serial + n - 2, "B6") == 0;
    }

    bool canReadFaults(uint64_t now) const {
        return supportsFaultRead() && faultBusReady(now) && faults.available(now);
    }

    bool refreshFaults(uint64_t now) {
        if (!canReadFaults(now)) return false;
        faults.start(now);
        return true;
    }

    bool refreshIdentity(uint64_t now) {
        if (faults.reading() || identity.wanted || !canReadIdentity(now)) return false;
        identity.restart();
        return true;
    }

    void prepare(uint64_t now, bool enabled) {
        if (pause != HcpPause::Idle) return;
        if (slot.pending) ++link.expired;
        slot = HcpSlot<Command>();
        faults.interrupt();
        identity.interrupted();
        pause = !enabled ? HcpPause::Disabled :
                link.ready(now) ? HcpPause::Requested : HcpPause::Offline;
    }

    void onStatus(const uint8_t *p, uint64_t now) {
        link.lastStatus = now;
        if (p[9] || p[10] || p[11] != 0x40) {
            closedSince = 0;
            if (faults.reading()) faults.interrupt();
        } else if (!closedSince) closedSince = now;
        flags = (p[19] << 8) | p[20];
        stationary = p[11] == 0 || p[11] == 0x20 || p[11] == 0x40 ||
                     p[11] == 0x80 || p[11] == 0x0a;
    }

    // Only called for frames accepted by HcpFrame::classify, function 0x17.
    void reply(const uint8_t *p, uint64_t now, HcpReply &out) {
        const uint8_t read = p[5], written = p[9], op = p[12], sub = p[13];
        const bool poll = op == 3 && written == 2 && read == 8;
        if (faults.reading() && (!faultBusReady(now) || (poll && (p[13] || p[14]))))
            faults.interrupt();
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
                } else if (const auto selector = faults.request(p[11], now)) {
                    out.bytes[6] = 0x22;
                    out.reg(2, selector);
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
