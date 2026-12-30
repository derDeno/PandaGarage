#pragma once
#include "policy.h"
#include "release.h"
#include <ArduinoJson.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include "pandacore/discovery.hpp"

namespace ha {
struct Entity {
    const char *type, *id, *name;
    const char *unit = nullptr;
    const char *deviceClass = nullptr;
};

inline bool enabled(std::string_view id, int external) {
    if (id == "co2") return external == 2 || external == 3;
    if (id == "eco2" || id == "tvoc") return external == 4;
    return true;
}

struct Subscription {
    int pending = -1;
    bool accepted = false;
    int64_t due = 0;
    bool needsRequest(int64_t now) const { return !accepted && now >= due; }
    void sent(int id, int64_t now) {
        pending = id;
        due = now + 10000000;
    }
    void acknowledge(int id, bool ok, int64_t now) {
        if (id <= 0 || pending != id) return;
        pending = -1;
        accepted = ok;
        due = now + 10000000;
    }
};

// A SUBACK must identify exactly one outstanding request. On collision
// invalidate every match so a second ACK cannot grant the wrong topic.
template<size_t N>
void acknowledgeSubscription(Subscription (&slots)[N], int id, bool ok, int64_t now) {
    if (id <= 0) return;
    unsigned matches = 0;
    for (const auto &slot : slots) matches += slot.pending == id;
    for (auto &slot : slots) slot.acknowledge(id, ok && matches == 1, now);
}

// A successful task creation can be followed by transport setup failure
// before the SDK posts its first event. Reuse normal reconnect backoff.
struct ClientWorker {
    bool started = false;

    template<class Stopped, class Stop>
    bool recover(bool disconnected, Stopped stopped, Stop stop) {
        if (!started) return false;
        if (!stopped() && (!disconnected || !stop())) return false;
        started = false;
        return true;
    }
};

// A retained drive state may be left over from the previous connection.
// Wait for this connection's QoS 1 offline publication before board birth.
struct DriveBirth {
    uint32_t generation = 0;
    int pending = -1;
    int64_t due = 0;
    bool confirmed = false, closing = false;

    void acknowledge(uint32_t session, int id) {
        if (!closing && generation == session && id > 0 && id == pending) confirmed = true;
    }
    template<class Publish, class Disconnect>
    bool ready(uint32_t session, int64_t now, Publish sendOffline, Disconnect disconnect) {
        if (session != generation) *this = DriveBirth{session};
        if (!session || closing) return false;
        if (!confirmed && now >= due) {
            // The SDK retries an unacknowledged QoS 1 publish. Never queue a
            // duplicate that could be retransmitted after we announce online.
            if (pending > 0) closing = disconnect();
            else pending = sendOffline();
            due = now + (pending > 0 ? 10000000 : 1000000);
        }
        return confirmed;
    }
};

// The publisher owns SUBACK processing, while commands arrive on the MQTT task.
// A late acknowledgement from a previous connection cannot arm a new one.
struct ControlSubscriptions {
    std::atomic<uint32_t> confirmed{0};
    bool update(uint32_t session, const Subscription *slots) {
        bool ready = true;
        for (unsigned i = 0; i < 6; ++i) ready &= slots[i].accepted;
        const auto next = ready ? session : 0;
        return confirmed.exchange(next) != next;
    }
    bool ready(uint32_t session) const { return session && confirmed.load() == session; }
    bool allows(uint32_t session, std::string_view topic, std::string_view value) const {
        return ready(session) || (topic == "/cover/set" && value == "stop") ||
               topic == "/light/switch" || topic == "/restart/set";
    }
};

// MQTT callbacks only request a refresh. The publisher owns the deadline.
struct Refresh {
    std::atomic<bool> requested{false};
    int64_t due = 0;
    bool take(int64_t now) {
        if (now < due || !requested.exchange(false)) return false;
        due = now + 5 * policy::second;
        return true;
    }
};

struct SensorReading {
    const char *id;
    float last = NAN;
    int64_t nextRefresh = 0;
    policy::Retained state{}, availability{};

    template<class Send>
    bool update(float value, float threshold, bool first, int64_t now, Send send) {
        const bool valid = std::isfinite(value);
        if (!valid) last = NAN;
        if (first) availability = {};
        if (valid && (first || !std::isfinite(last) || now >= nextRefresh ||
                      (last != value && fabsf(value - last) >= threshold))) {
            char text[24];
            snprintf(text, sizeof(text), "%.2f", value);
            if (!state.update(text, first || !std::isfinite(last), [&](const char *v) {
                    return send("/state", v);
                })) {
                last = NAN;
                return false;
            }
            last = value;
            nextRefresh = now + 60 * policy::second;
        }
        return availability.update(valid ? "online" : "offline", first, [&](const char *v) {
            return send("/availability", v);
        });
    }
};

struct Discovery {
    uint32_t done = 0;
    template<class Send>
    bool attempt(unsigned index, Send send) {
        const uint32_t mask = uint32_t(1) << index;
        if (!(done & mask) && send()) done |= mask;
        return (done & mask) != 0;
    }
};

inline std::string discoveryTopic(const char *device, const Entity &entity) {
    const bool update = std::string_view(entity.type) == "update";
    if (!update) {
        auto topic = pandacore::discovery::config_topic(entity.type, device, entity.id);
        if (!topic.empty()) return topic;
    }
    // Keep the original update topic and names accepted by earlier firmware.
    auto topic = std::string("homeassistant/") + entity.type + "/" + device;
    if (!update) topic += std::string("/") + entity.id;
    return topic + "/config";
}

inline std::string firmwareDiscovery(const Entity &entity, const char *device, const std::string &base,
                                     const pandacore::discovery::DeviceInfo &info) {
    namespace discovery = pandacore::discovery;
    const auto state = base + "/update/state";
    const auto availability = base + "/status";
    const auto uniqueId = std::string(device) + "_update";
    discovery::Entity firmware{discovery::Domain::update, device, device, entity.id, entity.name,
                              state.c_str(), availability.c_str()};
    firmware.unique_id = uniqueId.c_str();
    firmware.device = info;
    discovery::Publication config;
    if (!discovery::make(firmware, config)) {
        // Older settings allow spaces and other characters in the device name.
        firmware.device_id = "pandagarage";
        if (!discovery::make(firmware, config)) return {};
    }
    JsonDocument doc;
    if (deserializeJson(doc, config.json)) return {};
    doc["device"]["identifiers"][0] = device;
    doc["title"] = std::string(device) + " Firmware";
    doc["release_url"] = release::url;
    doc["icon"] = "mdi:cloud-download";
    std::string payload;
    if (doc.overflowed() || !serializeJson(doc, payload)) return {};
    return payload;
}

inline bool describe(JsonDocument &doc, const Entity &entity, const char *device, const std::string &base) {
    namespace discovery = pandacore::discovery;
    using Domain = discovery::Domain;
    const std::string_view id = entity.id, type = entity.type;
    const auto path = base + "/" + entity.id;
    const auto unique = std::string(device) + "_" + entity.id;
    const auto availability = base + "/status";
    const bool measurement = id == "temp" || id == "humidity" || id == "pressure" ||
                             id == "lux" || id == "co2" || id == "eco2" || id == "tvoc";
    if (type == "cover" || type == "light") {
        doc["name"] = entity.name;
        doc["uniq_id"] = unique;
        doc["dev"]["name"] = device;
        doc["dev"]["ids"][0] = device;
        if (entity.deviceClass) doc["dev_cla"] = entity.deviceClass;
        doc["stat_t"] = path + "/state";
        doc["cmd_t"] = path + (type == "light" ? "/switch" : "/set");
        if (type == "cover") {
            doc["position_topic"] = path + "/position";
            doc["set_position_topic"] = path + "/position/set";
            doc["payload_open"] = "open";
            doc["payload_close"] = "close";
            doc["payload_stop"] = "stop";
        }
    } else {
        const auto domain = type == "button" ? Domain::button :
                            type == "binary_sensor" ? Domain::binary_sensor : Domain::sensor;
        const auto state = id == "latest_log" ? base + "/log/state" : path + "/state";
        const auto command = path + "/set";
        discovery::Entity entry{domain, device, device, entity.id, entity.name,
                                type == "button" ? nullptr : state.c_str(), availability.c_str()};
        entry.unique_id = unique.c_str();
        entry.unit = entity.unit;
        entry.device_class = entity.deviceClass;
        entry.configuration = id == "restart";
        if (type == "button") entry.command_topic = command.c_str();
        if (id == "door_cycles" || id == "operating_hours") entry.state_class = "total_increasing";
        if (id == "last_fault") entry.value_template = "{{ value_json.state }}";
        discovery::Publication config;
        if (!discovery::make(entry, config)) {
            // As for firmware discovery, retain names from older installations.
            entry.device_id = "pandagarage";
            if (!discovery::make(entry, config)) return false;
        }
        if (deserializeJson(doc, config.json)) return false;
        doc["device"]["identifiers"][0] = device;
        if (id == "latest_log") {
            doc["json_attributes_topic"] = base + "/log/attributes";
            doc["icon"] = "mdi:text-box-outline";
            doc["force_update"] = true;
        }
        if (id == "last_fault") doc["json_attributes_topic"] = state;
        if (!measurement && type != "button") doc["entity_category"] = "diagnostic";
    }
    // Motion controls require both connections. Sensors have their own availability.
    if (measurement || type == "cover" || type == "light" || (type == "button" && id != "restart")) {
        doc.remove("availability_topic");
        doc["availability"][0]["topic"] = availability;
        doc["availability"][1]["topic"] = measurement ? path + "/availability" : base + "/drive/status";
        doc["availability_mode"] = "all";
    }
    return !doc.overflowed();
}

inline const char *faultDescription(uint8_t code) {
    switch (code) {
        case 3: return "Force limit reached while closing";
        case 4: return "Stop circuit interrupted";
        case 5: return "Force limit reached while opening";
        case 7: return "Communication error with a control or accessory board";
        default: return "Unknown error code";
    }
}
} // namespace ha
