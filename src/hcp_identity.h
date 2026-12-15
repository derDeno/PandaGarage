#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>

// The bus task owns the exchange. No flash, heap or log I/O in this path.
struct HcpIdentity {
    static constexpr uint8_t REQUEST_SERIAL = 5, REQUEST_FIRMWARE = 6;
    static constexpr uint32_t RETRY_MS = 30000;
    static constexpr uint8_t MAX_ATTEMPTS = 3;
    char serial[27] = {}, version[13] = {};
    uint8_t wanted = REQUEST_SERIAL;
    bool live = false;
    uint64_t confirmedAt = 0;
    bool firstValid = false;
    uint8_t serialRequests = 0, versionRequests = 0;
    uint32_t serialFrames = 0, versionFrames = 0, rejected = 0;
    const char *lastReject = nullptr;

    // Metadata only. Never copy serial numbers or other payloads to the log.
    struct Event {
        uint32_t ms;
        const char *result;
        uint8_t sub, counter, length;
    };
    static constexpr uint8_t HISTORY = 12;
    Event events[HISTORY] = {};
    uint32_t eventCount = 0;

    const char *source() const {
        return live ? "live" : serial[0] ? "cached" : "unavailable";
    }

    struct Product {
        const char *model = "";
        char article[8] = {};
        const char *revision = ""; // Points into this identity's serial.
    };

    // Decode the complete serial snapshot only. Never infer a model from
    // the revision or change the configured bus profile based on the model.
    Product product() const {
        Product result;
        const size_t n = strlen(serial);
        size_t digits = n;
        while (digits && serial[digits - 1] >= '0' && serial[digits - 1] <= '9') --digits;
        if (!digits || digits == n || (serial[digits - 1] != 'B' && serial[digits - 1] != 'b'))
            return result;
        const size_t end = digits - 1;
        result.revision = serial + end;
        const size_t width = sizeof(result.article) - 1;
        if (end < width) return result;
        for (size_t i = end - width; i < end; ++i)
            if (serial[i] < '0' || serial[i] > '9') return result;
        memcpy(result.article, serial + end - width, width);

        // Hörmann garage door operator catalogue, SupraMatic series 4.
        static const struct { const char *article; const char *name; } models[] = {
            {"4510307", "Hörmann SupraMatic E4"},
            {"4510320", "Hörmann SupraMatic P4"},
        };
        for (const auto &item : models) {
            if (strcmp(result.article, item.article) == 0) {
                result.model = item.name;
                break;
            }
        }
        return result;
    }

    // Only model literals escape the bus lock. A saved serial may be from
    // the previous drive, so it cannot identify the attached one for MQTT.
    const char *confirmedModel() const {
        return live ? product().model : "";
    }

    bool restore(const char *saved) {
        const size_t n = strlen(saved);
        if (!n || n >= sizeof(serial) || textLength(saved, n) != n) return false;
        memcpy(serial, saved, n + 1);
        split = n > 12;
        live = false;
        return true;
    }

    void interrupted() {
        firstValid = false;
        asked = false;
    }

    // Keep the last complete serial as a marked fallback during a manual read.
    void restart() {
        interrupted();
        live = false;
        version[0] = 0;
        wanted = REQUEST_SERIAL;
        serialRequests = versionRequests = 0;
        serialFrames = versionFrames = rejected = 0;
        lastReject = nullptr;
        split = strlen(serial) > 12;
    }

    uint8_t request(uint64_t now) {
        if (!wanted) return 0;
        if (attempts() && now - lastAttempt < RETRY_MS) return 0;
        if (attempts() == MAX_ATTEMPTS) {
            record(now, "timeout", wanted + 7);
            advance();
            if (!wanted) return 0;
        }
        lastAttempt = now;
        asked = true;
        ++attempts();
        record(now, "request", wanted + 7);
        // Keep a validated first half across retries on this same bus session.
        return wanted;
    }

    void transfer(uint8_t counter, uint8_t sub, const uint8_t *payload, size_t n, uint64_t now) {
        if (sub == 0x0c) ++serialFrames;
        else if (sub == 0x0d) ++versionFrames;
        else return;
        auto reject = [&](const char *why) {
            ++rejected;
            lastReject = why;
            record(now, why, sub, counter, n);
        };
        if (!asked || !wanted || sub != wanted + 7) return reject("unexpected");
        const bool sn = wanted == REQUEST_SERIAL;
        if (sn && (counter & 0x80)) {
            split = true;
            if (n < sizeof(first)) return reject("short_first");
            // Up to 12 characters fit in a single-frame answer. A short
            // duplicate must not displace a complete first half.
            const size_t used = textLength(reinterpret_cast<const char *>(payload), sizeof(first));
            if (used <= 12 || (firstValid && used < textLength(reinterpret_cast<const char *>(first), sizeof(first))))
                return reject("invalid_first");
            if (!firstValid) lastAttempt = now;  // Allow the second part a full reply window.
            memcpy(first, payload, sizeof(first));
            firstValid = true;
            record(now, "first", sub, counter, n);
            return;
        }
        if (n < 12) return reject("short_payload");
        if (sn && split && !firstValid) return reject("missing_first");
        char text[27] = {};
        const size_t offset = sn && split ? sizeof(first) : 0;
        if (offset) memcpy(text, first, offset);
        memcpy(text + offset, payload, 12);
        const size_t length = textLength(text, offset + 12);
        // Keep frame validation separate from padding. A blank second frame
        // after 14 full characters alone cannot confirm a split serial.
        if (!length || (offset && length == offset)) return reject("invalid_text");
        if (offset && length < offset && textLength(text + offset, 12))
            return reject("invalid_text");
        // A damaged reply may look like an early terminator. Never replace
        // an already known serial with only its prefix.
        if (sn && length < strlen(serial) && !memcmp(serial, text, length))
            return reject("invalid_text");
        text[length] = 0;
        memcpy(sn ? serial : version, text, length + 1);
        if (sn) {
            live = true;
            confirmedAt = now;
        }
        record(now, "complete", sub, counter, n);
        advance();
    }

   private:
    uint64_t lastAttempt = 0;
    bool split = false, asked = false;
    uint8_t first[14] = {};

    // HCP2 transfers use fixed-width fields. Padding after the printable
    // ASCII prefix can vary between reads, including 0x7f and 0xff.
    static size_t textLength(const char *text, size_t capacity) {
        size_t end = 0;
        while (end < capacity) {
            const uint8_t byte = static_cast<uint8_t>(text[end]);
            if (byte < 0x20 || byte > 0x7e) break;
            ++end;
        }
        while (end && text[end - 1] == ' ') --end;
        return end;
    }

    uint8_t &attempts() { return wanted == REQUEST_SERIAL ? serialRequests : versionRequests; }

    void record(uint64_t now, const char *result, uint8_t sub, uint8_t counter = 0, uint8_t length = 0) {
        events[eventCount++ % HISTORY] = {uint32_t(now), result, sub, counter, length};
    }

    void advance() {
        wanted = wanted == REQUEST_SERIAL ? REQUEST_FIRMWARE : 0;
        interrupted();
    }
};
