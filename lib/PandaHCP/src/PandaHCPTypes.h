#pragma once

#include <stdint.h>

enum class HcpHint : uint8_t { Unknown, Off, On };

namespace PandaHCP {
struct DoorState {
    enum State {
        OPEN,
        OPENING,
        CLOSED,
        CLOSING,
        HALFOPEN,
        MOVE_VENTING,
        VENT,
        MOVE_HALF,
        STOPPED
    };

    float targetPosition = 0;
    float currentPosition = 0;
    bool lightOn = false;
    State state = CLOSED;
    const char *translatedState = "not connected";
    const char *coverState = "not connected";
    bool changed = false;
    bool commandReady = false;
    bool stopReady = false;
    bool latePoll = false;
    HcpHint hint = HcpHint::Unknown;

    bool moving() const {
        return state == OPENING || state == CLOSING || state == MOVE_HALF || state == MOVE_VENTING;
    }
};

struct Statistics {
    uint32_t doorCycles, operatingHours;
    uint64_t receivedAt;
};

struct LastFault {
    uint64_t receivedAt;
    bool present;
    uint8_t code, detail;
    char driveTime[17];
};
}  // namespace PandaHCP
