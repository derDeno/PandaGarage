#pragma once
#include <cstdio>
#include <cstdint>
#include <iterator>
#include <string_view>
#include "pandacore/web_assets.hpp"

namespace webui {
struct Asset {
    std::string_view path;
    const char *etag;
    uint32_t length;
};
#include "webui_assets.h"

inline const Asset *lookup(std::string_view path, bool configured) {
    if (path == "/") path = configured ? "/index.html" : "/captive.html";
    if (!configured && path == "/captive/restore") path = "/settings/backup.html";
    if (path == "/settings" || path == "/settings/") path = "/settings/index.html";
    if (path.size() > 100 || path.find("..") != path.npos || path.find('\\') != path.npos) return nullptr;
    for (const auto &file : assets) {
        if (path == file.path || (file.path.size() == path.size() + 5 &&
            file.path.substr(path.size()) == ".html" && file.path.substr(0, path.size()) == path))
            return &file;
    }
    return nullptr;
}

inline bool matches(std::string_view header, std::string_view etag) {
    while (!header.empty()) {
        auto comma = header.find(',');
        auto item = header.substr(0, comma);
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) item.remove_prefix(1);
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) item.remove_suffix(1);
        if (item.substr(0, 2) == "W/") item.remove_prefix(2);
        if (item == "*" || item == etag) return true;
        if (comma == header.npos) break;
        header.remove_prefix(comma + 1);
    }
    return false;
}

inline bool complete(uint32_t (*crc)(uint32_t, const uint8_t *, uint32_t)) {
    uint32_t actual = 0;
    for (const auto &file : assets) {
        const auto *embedded = pandacore::web::find(file.path.data());
        if (!embedded || embedded->size != file.length || embedded->size < 18 ||
            embedded->gzip[0] != 0x1f || embedded->gzip[1] != 0x8b) return false;
        actual = crc(actual, embedded->gzip, file.length);
    }
    if (actual != checksum) return false;
    for (auto path : {"/", "/auth", "/captive", "/info", "/logs", "/settings", "/settings/update",
                      "/settings/backup", "/assets/js/backup.js", "/assets/js/backup-worker.js",
                      "/settings/wifi", "/settings/ha", "/settings/device", "/settings/security",
                      "/shared/i18n.js", "/shared/release-notes.js", "/shared/ota.js", "/shared/ota.css",
                      "/assets/css/ui.css", "/assets/js/app.js", "/assets/js/captive.js",
                      "/assets/js/dashboard.js", "/assets/js/settings.js", "/assets/js/hcp.js",
                      "/assets/js/i18n/en.json", "/assets/js/i18n/de.json", "/assets/js/i18n/es.json",
                      "/assets/js/i18n/fr.json", "/assets/js/i18n/it.json", "/assets/js/i18n/nl.json"})
        if (!lookup(path, true)) return false;
    return true;
}

enum class Page { Asset, Redirect, SetupRedirect, Recovery };

inline bool appleProbe(std::string_view path, std::string_view host, std::string_view agent) {
    constexpr std::string_view assistant = "CaptiveNetworkSupport";
    if (path == "/hotspot-detect.html" || path == "/library/test/success.html" ||
        agent.substr(0, assistant.size()) == assistant) return true;
    if (host.size() >= 3 && host.substr(host.size() - 3) == ":80") host.remove_suffix(3);
    if (!host.empty() && host.back() == '.') host.remove_suffix(1);
    constexpr std::string_view name = "captive.apple.com";
    if (host.size() != name.size()) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        char c = host[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != name[i]) return false;
    }
    return true;
}

// Keep the wizard and all credentials on the numeric AP origin. The probe
// response contains only a link and navigation, even for an arbitrary Host.
struct PortalRedirect {
    char location[48];
    char body[320];
    bool landing;

    PortalRedirect(Page page, unsigned a, unsigned b, unsigned c, unsigned d, bool apple = false)
        : landing(apple && page == Page::Redirect) {
        const char *path = page == Page::SetupRedirect ? "/captive/recovery" : "/captive";
        std::snprintf(location, sizeof(location), "http://%u.%u.%u.%u%s", a, b, c, d, path);
        if (landing) {
            std::snprintf(body, sizeof(body),
                          "<!doctype html><html><head><title>PandaGarage</title>"
                          "<meta name=viewport content=\"width=device-width\">"
                          "<meta http-equiv=refresh content=\"0;url=%s\"></head>"
                          "<body><a href=\"%s\">PandaGarage</a></body></html>", location, location);
        } else {
            std::snprintf(body, sizeof(body),
                          "<!doctype html><title>PandaGarage</title><a href=\"%s\">PandaGarage</a>", location);
        }
    }
};

inline Page route(bool configured, bool ready, std::string_view path) {
    if (configured) {
        if (path == "/recovery" || (!ready && (path == "/" || path == "/settings/update")))
            return Page::Recovery;
        return Page::Asset;
    }
    if (path == "/recovery") return Page::SetupRedirect;
    if (path == "/captive/recovery") return Page::Recovery;
    if (path == "/captive" || path == "/captive.html" || path == "/captive/restore") return ready ? Page::Asset : Page::Recovery;
    return path == "/shared/i18n.js" || path.substr(0, 8) == "/assets/" ? Page::Asset : Page::Redirect;
}
} // namespace webui
