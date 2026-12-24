#pragma once
#include "pandacore/discovery.hpp"

namespace release {
constexpr char url[] = "https://github.com/derDeno/PandaGarage/releases/latest";
constexpr char picture[] = "https://raw.githubusercontent.com/derDeno/PandaGarage/refs/heads/gh-pages/img/logo.png";
constexpr char repository[] = "derDeno/PandaGarage";
constexpr char assetPrefix[] = "pandagarage";
struct Status {
    std::string latestVersion;
    bool installing = false;

    std::string payload(const char *installed, int percent) const {
        return pandacore::discovery::firmware_state({installed, latestVersion, url, picture, installing, percent});
    }
};

Status updateStatus();
} // namespace release
