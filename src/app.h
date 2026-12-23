#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "hcp_settings.h"
#include <PandaHCP.h>
#include <esp_app_desc.h>
#include <esp_netif.h>
#include "pandacore/storage.hpp"

inline const char *firmwareVersion() { return esp_app_get_description()->version; }

struct Settings {
    char serial[18] = "n/a", hardware[18] = "n/a";
    char name[65]{}, language[4] = "en", token[65]{};
    char ssid[33]{}, password[65]{};
    char broker[65]{}, user[33]{}, secret[65]{};
    int32_t port = 1883;
    bool configured = false, auth = true, mqtt = false, pause = true;
    bool accessLog = false, recovery = false;
    char repairKey[17]{};
    bool replaceAdmin = false;
    int external = 0, tempUnit = 0, interval = 10000;
    bool combine = false;
    float thresholds[4]{};
    int logLevel = 0;
    HcpBusSettings bus;
};
extern Settings settings;
extern esp_netif_t *station;

class Store {
    pandacore::storage::Namespace storage;
    esp_err_t error;
public:
    inline static uint8_t active = 0; // assigned once at boot
    static const char *bank(const char *ns, uint8_t slot = active) {
        if (!slot) return ns;
        if (!strcmp(ns, "deviceSettings")) return "deviceAlt";
        if (!strcmp(ns, "haSettings")) return "haAlt";
        if (!strcmp(ns, "security")) return "securityAlt";
        if (!strcmp(ns, "wifi")) return "wifiAlt";
        return ns;
    }
    Store(const char *ns, bool write = false, uint8_t slot = active)
        : storage(bank(ns, slot), write ? NVS_READWRITE : NVS_READONLY), error(storage.status()) {}
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;
    bool readable() const { return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND; }
    template<size_t N> bool read(const char *key, char (&out)[N]) {
        size_t size = N;
        return !error && nvs_get_str(storage.handle(), key, out, &size) == ESP_OK;
    }
    bool populated() const {
        size_t used = 0;
        return !error && nvs_get_used_entry_count(storage.handle(), &used) == ESP_OK && used;
    }
    bool optionalString(const char *key, char *out, size_t size) {
        const auto result = error ? error : nvs_get_str(storage.handle(), key, out, &size);
        if (result == ESP_ERR_NVS_NOT_FOUND) out[0] = 0;
        return result == ESP_OK || result == ESP_ERR_NVS_NOT_FOUND;
    }
    bool optionalByte(const char *key, uint8_t &value) {
        uint8_t stored = 0;
        const auto result = error ? error : nvs_get_u8(storage.handle(), key, &stored);
        if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) return false;
        value = result == ESP_OK ? stored : 0;
        return true;
    }
    uint8_t byte(const char *key, uint8_t fallback = 0) {
        uint8_t value;
        return !error && nvs_get_u8(storage.handle(), key, &value) == ESP_OK ? value : fallback;
    }
    int32_t integer(const char *key, int32_t fallback) {
        int32_t value;
        return !error && nvs_get_i32(storage.handle(), key, &value) == ESP_OK ? value : fallback;
    }
    float threshold() {
        float value;
        size_t size = sizeof(value);
        return !error && nvs_get_blob(storage.handle(), "thresholdTemp", &value, &size) == ESP_OK &&
               size == sizeof(value) ? value : 0.5f;
    }
    void setThreshold(float value) {
        if (!error) error = nvs_set_blob(storage.handle(), "thresholdTemp", &value, sizeof(value));
    }
    void set(const char *key, const char *value) {
        if (!error && value) error = nvs_set_str(storage.handle(), key, value);
    }
    void setByte(const char *key, uint8_t value) {
        if (!error) error = nvs_set_u8(storage.handle(), key, value);
    }
    void setInt(const char *key, int32_t value) {
        if (!error) error = nvs_set_i32(storage.handle(), key, value);
    }
    bool commit() { return !error && storage.commit() == ESP_OK; }
    bool clear() { return !error && nvs_erase_all(storage.handle()) == ESP_OK && commit(); }
};

bool hashPassword(const char *password, char (&token)[65]);
bool restartSoon();
bool busy();
class UploadDeadline;
bool beginUpdate(const UploadDeadline &deadline);
bool factoryReset();
void recordLog(const char *source, const char *message, int level = 0);
bool resetPending();
bool claimMaintenance(bool retryReset = false);
void finishMaintenance(bool restart = true, uint32_t restartDelayMs = 250);
void loadNetworkRequest();
bool requestNetwork(const char *ssid = nullptr, const char *password = nullptr);
bool saveWifi(const char *ssid, const char *password);
bool networkOnline();
void startNetwork(bool verifyOnly = false);
bool activateBank(uint8_t marker);
bool testNetwork(const char *ssid, const char *password);
void startServer();
bool serverReady();
void startMqtt();
bool mqttConnected();
void doorChanged();
void updateProgress(int percent);
void rememberLog(const char *source, const char *message, int level);
void publishSensorSnapshot(bool first);
void sendEvents(bool sensor = false);
void startPeripherals();
bool playTune(int tune);
void describeSensors(JsonObject out);
bool publishSensor(const char *id, float value, bool first, float threshold = 0);
