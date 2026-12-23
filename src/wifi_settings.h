#pragma once
#include <cstddef>

namespace credentials {
enum class Setup { New, Resume, Configured, Repair };

inline Setup setupState(unsigned done, unsigned saved, unsigned pending) {
    if (done > 1 || saved > 1 || pending > 1) return Setup::Repair;
    if (done) return saved ? Setup::Configured : Setup::Repair;
    if (!saved) return Setup::New;
    return pending ? Setup::Resume : Setup::Repair;
}

template<class Store>
bool completeSetup(Store &security) {
    security.setByte("setupDone", 1);
    if (!security.commit()) return false;
    security.setByte("setupPending", 0);
    return security.commit();
}

template<class Store, size_t S, size_t P>
bool load(Store &wifi, char (&ssid)[S], char (&password)[P]) {
    const bool restore = wifi.byte("restore");
    return wifi.read(restore ? "oldSsid" : "ssid", ssid) && ssid[0] &&
           wifi.read(restore ? "oldPwd" : "pwd", password);
}

template<class Store>
bool save(Store &wifi, const char *currentSsid, const char *currentPassword,
          const char *ssid, const char *password) {
    // NVS guarantees individual key writes, not a transaction across two strings.
    if (currentSsid[0] && !wifi.byte("restore")) {
        wifi.set("oldSsid", currentSsid);
        wifi.set("oldPwd", currentPassword);
        if (!wifi.commit()) return false;
        wifi.setByte("restore", 1);
        if (!wifi.commit()) return false;
    }
    wifi.set("ssid", ssid);
    wifi.set("pwd", password);
    wifi.setByte("set", 1);
    if (!wifi.commit()) return false;
    wifi.setByte("restore", 0);
    if (!wifi.commit()) return false;
    if (currentSsid[0]) {
        wifi.set("oldSsid", "");
        wifi.set("oldPwd", "");
        wifi.commit();
    }
    return true;
}

// Setup may be retried without a reboot after the Wi-Fi commit succeeded
// but the security commit failed. Preserve that pair just like a network
// change, even though the running application still has an empty SSID.
template<class Store>
bool provision(Store &security, Store &wifi, const char *token,
               const char *ssid, const char *password) {
    char previous[33]{}, previousPassword[65]{};
    if (wifi.byte("set") && !load(wifi, previous, previousPassword)) return false;
    security.set("adminPwd", token);
    security.setByte("setupPending", 1);
    return security.commit() && save(wifi, previous, previousPassword, ssid, password) &&
           completeSetup(security);
}
} // namespace credentials
