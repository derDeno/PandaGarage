#pragma once
#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>

namespace release {
constexpr char url[] = "https://github.com/derDeno/PandaGarage/releases/latest";
constexpr int64_t day = 86400LL * 1000000;
constexpr int64_t retry = 900LL * 1000000;
struct Tag { char value[64]{}; };

// Filter while streaming so the release notes and asset list never have to
// fit in the ESP32 heap. Only a complete, stable release replaces the cache.
template<class Reader>
bool parse(Reader &input, Tag &out) {
    JsonDocument filter, result;
    filter["tag_name"] = true;
    filter["draft"] = true;
    filter["prerelease"] = true;
    if (filter.overflowed() || deserializeJson(result, input, DeserializationOption::Filter(filter)) ||
        result.overflowed() || !result["draft"].is<bool>() || result["draft"].as<bool>() ||
        !result["prerelease"].is<bool>() || result["prerelease"].as<bool>()) return false;
    auto tag = result["tag_name"].as<JsonString>();
    if (!tag || !tag.size() || tag.size() >= sizeof(out.value)) return false;
    for (size_t i = 0; i < tag.size(); ++i)
        if (static_cast<unsigned char>(tag.c_str()[i]) <= 32) return false;
    memcpy(out.value, tag.c_str(), tag.size() + 1);
    return true;
}

inline void describe(JsonDocument &state, const char *installed, const Tag &latest, int percent) {
    state["installed_version"] = installed;
    if (latest.value[0]) state["latest_version"] = static_cast<const char *>(latest.value);
    state["entity_picture"] = "https://raw.githubusercontent.com/derDeno/PandaGarage/refs/heads/gh-pages/img/logo.png";
    state["release_url"] = url;
    if (percent >= 0 && percent <= 100) state["update_percentage"] = percent;
    else state["update_percentage"] = nullptr;
}

bool take(Tag &result);
} // namespace release
