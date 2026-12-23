#pragma once
#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>

namespace release {
constexpr char url[] = "https://github.com/derDeno/PandaGarage/releases/latest";
constexpr char repository[] = "derDeno/PandaGarage";
// The public 2.0.0 asset has the old Arduino project identity.
constexpr char firmwareAsset[] =
    R"(^PandaGarage-HW-2-firmware-(2\.[1-9][0-9]*|([3-9]|[1-9][0-9]+)\.[0-9]+)\.[0-9]+\.bin$)";
constexpr int64_t day = 86400LL * 1000000;
constexpr int64_t retry = 900LL * 1000000;
struct Tag { char value[64]{}; };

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
