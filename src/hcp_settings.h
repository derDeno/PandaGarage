#pragma once

#include <stdint.h>
#include <string.h>

// The address belongs to the preset unless the user explicitly opts out.
// Persist all three choices in a single NVS write so they change together.
struct HcpBusSettings {
    bool gateway = false;
    bool expert = false;
    uint8_t address = 2;

    uint8_t preset() const { return gateway ? 42 : 2; }

    uint8_t packed() const {
        return address | (gateway ? 0x40 : 0) | (expert ? 0x80 : 0);
    }

    void load(uint8_t stored, bool oldGateway, uint8_t oldAddress) {
        const uint8_t id = stored & 0x3f;
        if (id == 2 || id == 42) {
            gateway = stored & 0x40;
            expert = stored & 0x80;
            address = expert ? id : preset();
        } else {
            // 0.3.6 allowed arbitrary pairs. Preserve existing bus membership.
            gateway = oldGateway;
            address = oldAddress == 42 ? 42 : 2;
            expert = address != preset();
        }
    }

    bool apply(const char *profile, const char *id, const char *mode) {
        HcpBusSettings next = *this;
        if (profile) {
            if (!strcmp(profile, "gateway")) next.gateway = true;
            else if (!strcmp(profile, "legacy")) next.gateway = false;
            else return false;
        }
        if (mode) {
            if (!strcmp(mode, "true")) next.expert = true;
            else if (!strcmp(mode, "false")) next.expert = false;
            else return false;
        }
        if (id) {
            if (!strcmp(id, "2")) next.address = 2;
            else if (!strcmp(id, "42")) next.address = 42;
            else return false;
        }
        if (!next.expert) {
            if (id && next.address != next.preset()) return false;
            next.address = next.preset();
        }
        *this = next;
        return true;
    }
};
