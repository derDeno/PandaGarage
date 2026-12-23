#pragma once
#include "pandacore/captive_dns.hpp"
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
    uint8_t address[4];
    memcpy(address, &ipv4NetworkOrder, sizeof(address));
    const auto flags = packet[2];
    auto size = pandacore::captive_dns::reply(packet, length, capacity, address);
    if (!size) return 0;
    const auto end = size - (packet[7] ? 16 : 0);
    if (end < 18 || packet[end - 2] || packet[end - 1] != 1) return 0;
    // Keep an IPv4 answer for ANY queries and the short portal TTL.
    if (packet[end - 4] == 0 && packet[end - 3] == 255) {
        packet[2] = flags;
        packet[end - 3] = 1;
        size = pandacore::captive_dns::reply(packet, end, capacity, address);
        packet[end - 3] = 255;
    }
    if (size > end) packet[end + 9] = 5;
    return size;
}
} // namespace captive
