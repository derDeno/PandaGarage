#pragma once
#include <ArduinoJson.h>
#include <cmath>
#include "input.h"
#include "policy.h"

namespace backup {
struct IntOption {
    const char *field, *key, *group;
    int initial, min, max;
};
constexpr IntOption options[] = {
    {"sensorUpdateInterval", "sensorInterval", "sensors", 10000, 500, 600000},
    {"tempUnit", "tempUnit", "sensors", 0, 0, 1},
    {"thresholdHumidity", "thresholdHum", "sensors", 1, 0, 100000},
    {"thresholdPressure", "thresholdPres", "sensors", 1, 0, 100000},
    {"thresholdLight", "thresholdLux", "sensors", 10, 0, 100000},
    {"externalSensor", "extSensor", "sensors", 0, 0, 5},
    {"buzzerTune", "buzzerTune", "device", 0, 0, 3},
    {"logLevel", "logLevel", "device", 0, 0, 4}
};
struct Flag { const char *field, *key, *group; };
constexpr Flag flags[] = {
    {"externalSensorSet", "extSensorSet", "sensors"}, {"combineSensors", "combineSensors", "sensors"},
    {"buzzerSet", "buzzerSet", "device"}, {"buzzerOpening", "buzzerOpening", "device"},
    {"buzzerClosing", "buzzerClosing", "device"}, {"logAccess", "logAccess", "device"}, {"hcpPause", "hcpPause", "drive"}
};


inline bool permitted(bool configured, bool recovery, bool ap, bool admin, bool exporting) {
    if (recovery) return false;
    return configured ? admin : ap && !exporting;
}

constexpr const char *groups[] = {"device", "wifi", "ha", "sensors", "drive", "security"};

inline bool stringValue(JsonVariantConst v, size_t max, size_t min = 0) {
    auto s = v.as<JsonString>();
    return s && s.size() >= min && s.size() <= max && strlen(s.c_str()) == s.size();
}

inline bool integer(JsonVariantConst v, int lo, int hi) {
    return v.is<int>() && v.as<int>() >= lo && v.as<int>() <= hi;
}

inline bool busSettings(JsonObjectConst drive, HcpBusSettings &bus) {
    if (!stringValue(drive["hcpProfile"], 7) || !drive["hcpExpert"].is<bool>() ||
        !integer(drive["hcpAddress"], 0, 255)) return false;
    char address[4];
    snprintf(address, sizeof(address), "%d", drive["hcpAddress"].as<int>());
    return bus.apply(drive["hcpProfile"], address, drive["hcpExpert"].as<bool>() ? "true" : "false");
}

inline bool valid(JsonObjectConst config) {
    auto device = config["device"], wifi = config["wifi"], ha = config["ha"];
    auto security = config["security"], temp = config["sensors"]["thresholdTemp"];
    HcpBusSettings bus;
    if (config.size() != 6 || device.size() != 8 || wifi.size() != 2 || ha.size() != 5 ||
        config["sensors"].size() != 9 || config["drive"].size() != 4 || security.size() != 2 ||
        !stringValue(device["name"], 63, 3) || !validName(device["name"].as<const char *>()) ||
        !stringValue(device["lang"], 2, 2) ||
        !stringValue(wifi["ssid"], 32, 1) || !stringValue(wifi["pwd"], 64) ||
        !stringValue(ha["ip"], 64) || !stringValue(ha["user"], 32) ||
        !stringValue(ha["pwd"], 64) || !integer(ha["port"], 1, 65535) ||
        !ha["activate"].is<bool>() || (ha["activate"].as<bool>() && !ha["ip"].as<const char *>()[0]) ||
        !security["useAuth"].is<bool>() || !stringValue(security["adminPwd"], 64, 64) ||
        !policy::validToken(security["adminPwd"]) ||
        !temp.is<float>() || !std::isfinite(temp.as<float>()) || temp.as<float>() < 0 ||
        !busSettings(config["drive"], bus)) return false;
    if (strpbrk(security["adminPwd"].as<const char *>(), "ABCDEF")) return false;
    for (auto f : flags) if (!config[f.group][f.field].is<bool>()) return false;
    for (auto f : options) if (!integer(config[f.group][f.field], f.min, f.max)) return false;
    for (auto lang : {"de", "en", "es", "fr", "it", "nl"})
        if (device["lang"] == lang) return true;
    return false;
}

inline bool compatible(JsonObjectConst data) {
    if (data.size() != 5 || !integer(data["schema"], 1, 1) ||
        data["hardware"] != "HW-2" || !stringValue(data["firmware"], 32, 1) ||
        !stringValue(data["created"], 24, 24)) return false;
    // The schema, rather than a particular firmware patch version, defines compatibility.
    const char *stamp = data["created"];
    constexpr char pattern[] = "dddd-dd-ddTdd:dd:dd.dddZ";
    for (size_t i = 0; i < sizeof(pattern) - 1; ++i)
        if (pattern[i] == 'd' ? stamp[i] < '0' || stamp[i] > '9' : stamp[i] != pattern[i]) return false;
    return valid(data["settings"]);
}

// Partial imports always start from the complete local configuration.
inline bool merge(JsonObject config, JsonObjectConst incoming, JsonArrayConst selected, bool fresh) {
    if (!valid(incoming) || !selected.size() || selected.size() > 6) return false;
    unsigned mask = 0;
    for (auto key : selected) {
        unsigned bit = 1;
        for (auto name : groups) {
            if (key == name) {
                if ((mask & bit) || !config[name].set(incoming[name])) return false;
                mask |= bit;
                break;
            }
            bit <<= 1;
        }
        if (bit == 64) return false;
    }
    return (!fresh || mask == 63) && valid(config);
}

template<class Db>
bool stage(JsonObjectConst config, Db &device, Db &wifi, Db &ha, Db &security) {
    HcpBusSettings bus;
    if (!valid(config) || !busSettings(config["drive"], bus) ||
        !device.clear() || !wifi.clear() || !ha.clear() || !security.clear()) return false;
    device.set("name", config["device"]["name"]);
    device.set("lang", config["device"]["lang"]);
    device.setByte("hcpBus", bus.packed());
    device.setThreshold(config["sensors"]["thresholdTemp"]);
    for (auto f : flags) device.setByte(f.key, config[f.group][f.field].as<bool>());
    for (auto f : options) device.setInt(f.key, config[f.group][f.field]);
    wifi.set("ssid", config["wifi"]["ssid"]);
    wifi.set("pwd", config["wifi"]["pwd"]);
    wifi.setByte("set", 1);
    ha.setByte("activate", config["ha"]["activate"].as<bool>());
    for (auto k : {"ip", "user", "pwd"}) ha.set(k, config["ha"][k]);
    ha.setInt("port", config["ha"]["port"]);
    security.set("adminPwd", config["security"]["adminPwd"]);
    security.setByte("useAuth", config["security"]["useAuth"].as<bool>());
    security.setByte("setupDone", 1);
    return device.commit() && wifi.commit() && ha.commit() && security.commit();
}

// A single NVS byte selects one complete bank. Consume a pending trial
// before starting the radio so a reset during the test keeps the old bank.
constexpr uint8_t trial = 2, purgeAccess = 4;
template<class Write, class Test>
bool resolve(uint8_t marker, Write write, Test test, uint8_t &active) {
    if (marker > 7) return false;
    active = marker & 1;
    if (marker & trial) {
        if (!write(active)) return false;
        if (!test(active ^ 1)) return true;
        active ^= 1;
        if (!write(active | (marker & purgeAccess))) return false;
    }
    return true;
}
} // namespace backup
