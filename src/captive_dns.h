#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace captive {
// Aggregate only. Never retain client addresses, hostnames or request contents.
inline std::atomic<bool> listening{};
inline std::atomic<uint32_t> queries{}, ipv4Replies{}, sendErrors{}, appleProbes{}, redirects{};
inline std::atomic<uint32_t> appleReplies{}, testReplies{}, landingPages{}, setupPages{};

// Compare the question in an IPv4 response built below, without logging names.
inline void countReply(const uint8_t *packet, size_t size) {
    if (size < 12 + 5 + 16 || !packet[7]) return;
    ++ipv4Replies;
    const std::string_view question(reinterpret_cast<const char *>(packet + 12), size - 12 - 5 - 16);
    auto matches = [&](std::string_view wire) {
        if (question.size() != wire.size()) return false;
        for (size_t i = 0; i < wire.size(); ++i) {
            char c = question[i];
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (c != wire[i]) return false;
        }
        return true;
    };
    if (matches("\007captive\005apple\003com")) ++appleReplies;
    if (matches("\006portal\004test")) ++testReplies;
}

// ESP-IDF can return the configured IP and resolve index zero to another
// interface before the AP starts. Only bind to the active SoftAP ("apN").
inline bool ready(bool up, const char *name) {
    return up && name[0] == 'a' && name[1] == 'p' && name[2] >= '0' && name[2] <= '9';
}

// One uncompressed question. Return only that question and our answer,
// never reflect EDNS options or other records supplied by the requester.
inline size_t answer(uint8_t *packet, size_t length, size_t capacity, uint32_t ipv4NetworkOrder) {
    if (length < 17 || length > capacity || (packet[2] & 0xfe) ||
        packet[4] || packet[5] != 1 || packet[6] || packet[7] || packet[8] || packet[9])
        return 0;
    size_t cursor = 12;
    while (cursor < length && packet[cursor]) {
        size_t label = packet[cursor++];
        if (label > 63 || label > length - cursor) return 0;
        cursor += label;
    }
    if (cursor == 12 || cursor - 12 >= 255 || length - cursor < 5) return 0;
    ++cursor;
    const unsigned type = (packet[cursor] << 8) | packet[cursor + 1];
    if (packet[cursor + 2] || packet[cursor + 3] != 1) return 0;
    cursor += 4;

    // Let clients reuse the IPv4 result briefly while opening the portal.
    // AAAA and other types still get NOERROR with no data.
    packet[2] = 0x84 | (packet[2] & 1);
    packet[3] = 0;
    packet[10] = packet[11] = 0;
    if (type != 1 && type != 255) return cursor;
    constexpr uint8_t record[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 5, 0, 4};
    if (capacity - cursor < sizeof(record) + 4) return 0;
    packet[7] = 1;
    memcpy(packet + cursor, record, sizeof(record));
    cursor += sizeof(record);
    memcpy(packet + cursor, &ipv4NetworkOrder, 4);
    return cursor + 4;
}
} // namespace captive
