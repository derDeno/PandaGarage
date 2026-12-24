#pragma once
#include "pandacore/discovery.hpp"

namespace release {
constexpr char url[] = "https://github.com/derDeno/PandaGarage/releases/latest";
constexpr char picture[] = "https://raw.githubusercontent.com/derDeno/PandaGarage/refs/heads/gh-pages/img/logo.png";
constexpr char repository[] = "derDeno/PandaGarage";
// The public 2.0.0 asset has the old Arduino project identity.
constexpr char firmwareAsset[] =
    R"(^PandaGarage-HW-2-firmware-(2\.[1-9][0-9]*|([3-9]|[1-9][0-9]+)\.[0-9]+)\.[0-9]+\.bin$)";
struct Status {
    std::string latestVersion;
    bool installing = false;

    std::string payload(const char *installed, int percent) const {
        return pandacore::discovery::firmware_state({installed, latestVersion, url, picture, installing, percent});
    }
};

Status updateStatus();
} // namespace release
