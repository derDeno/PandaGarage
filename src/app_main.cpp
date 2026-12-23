#include "app.h"
#include "storage.h"
#include "backup.h"
#include "policy.h"
#include "runtime.h"
#include "wifi_settings.h"
#include <driver/gpio.h>
#include "pandacore/ota.hpp"
#include <esp_task_wdt.h>
#include <atomic>
#include <esp_efuse.h>
#include <esp_random.h>
#include <bootloader_random.h>
#include <algorithm>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs_flash.h>
#include <psa/crypto.h>

Settings settings;
enum class Mode { Running, Validating, Maintenance, Restarting };
static std::atomic<Mode> mode{Mode::Running};
static policy::ResetState resetState;
static TaskHandle_t application;
static void wakeApplication() { if (application) xTaskNotifyGive(application); }

bool busy() { return mode != Mode::Running; }
bool restartSoon() {
    if (!claimMaintenance()) return false;
    finishMaintenance(true);
    return true;
}
bool resetPending() { return resetState.pending.load(); }
bool claimMaintenance(bool retryReset) {
    if (!resetState.allowsMaintenance(retryReset)) return false;
    // Reserve under the same controller lock as motion commands, before
    // changing settings, touching flash or committing to a restart.
    if (settings.configured && !PandaHCP::tryReservePause()) return false;
    Mode expected = Mode::Running;
    if (mode.compare_exchange_strong(expected, Mode::Maintenance)) {
        if (resetState.allowsMaintenance(retryReset)) return true;
        finishMaintenance(false);
        return false;
    }
    if (settings.configured) PandaHCP::cancelPause();
    return false;
}
static std::atomic<uint32_t> restartDelay{250};

void finishMaintenance(bool restart, uint32_t restartDelayMs) {
    if (restart) restartDelay = restartDelayMs;
    if (!restart && settings.configured) PandaHCP::cancelPause();
    mode = restart ? Mode::Restarting : Mode::Running;
    wakeApplication();
}

bool hashPassword(const char *password, char (&token)[65]) {
    uint8_t digest[32];
    size_t written;
    if (psa_hash_compute(PSA_ALG_SHA_256, reinterpret_cast<const uint8_t *>(password),
                         strlen(password), digest, sizeof(digest), &written) != PSA_SUCCESS ||
        written != sizeof(digest)) return false;
    for (size_t i = 0; i < written; ++i) snprintf(token + i * 2, 3, "%02x", digest[i]);
    return true;
}

bool factoryReset() {
    Store journal("pgReset", true), wifi("wifi", true), ha("haSettings", true),
          device("deviceSettings", true), security("security", true);
    auto clearOtherData = [] {
        if (!clearLogs()) return false;
        for (auto ns : {"wifi", "deviceSettings", "haSettings", "security", "pgBackup"})
            if (!Store(ns, true, Store::active ^ 1).clear()) return false;
        return true;
    };
    if (resetState.run(clearOtherData, journal, wifi, ha, device, security)) return true;
    // A failed commit may still have made the intent durable.
    Store check("pgReset");
    uint8_t marker;
    if (!check.optionalByte("pending", marker) || marker) resetState.pending = true;
    return false;
}

bool activateBank(uint8_t marker) {
    Store control("pgBackup", true);
    control.setByte("bank", marker);
    return control.commit();
}

static bool loadSettings() {
    Store security("security"), wifi("wifi"), device("deviceSettings"), ha("haSettings");
    if (!security.readable() || !wifi.readable() || !device.readable()) return false;
    auto &s = settings;
    char identity[18]{};
    if (esp_efuse_read_block(EFUSE_BLK3, identity, 0, 136) == ESP_OK) {
        if (auto *separator = strchr(identity, '|')) {
            *separator++ = 0;
            strlcpy(s.serial, identity, sizeof(s.serial));
            strlcpy(s.hardware, separator, sizeof(s.hardware));
        }
    }
    const auto provisioned = security.byte("setupDone");
    const auto savedNetwork = wifi.byte("set");
    const auto setup = credentials::setupState(provisioned, savedNetwork, security.byte("setupPending"));
    s.configured = setup == credentials::Setup::Configured || setup == credentials::Setup::Resume;
    s.auth = security.byte("useAuth", 1);
    if (!security.read("adminPwd", s.token) || !strcmp(s.token, "admin")) {
        if (provisioned || savedNetwork || !hashPassword("admin", s.token)) return false;
    }
    if (!policy::validToken(s.token) || setup == credentials::Setup::Repair) return false;
    if (!device.read("name", s.name) || !s.name[0]) {
        uint8_t mac[6];
        if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return false;
        snprintf(s.name, sizeof(s.name), "PandaGarage-%02X%02X", mac[4], mac[5]);
    }
    device.read("lang", s.language);
    s.bus.load(device.byte("hcpBus", 0xff), device.byte("hcpGateway"), device.byte("hcpAddress", 2));
    s.pause = device.byte("hcpPause", 1);
    s.logLevel = device.integer("logLevel", 0);
    s.accessLog = device.byte("logAccess");
    s.external = device.byte("extSensorSet") ? device.integer("extSensor", 0) : 0;
    if (s.external < 0 || s.external > 5) s.external = 0;
    s.interval = std::clamp<int>(device.integer("sensorInterval", 10000), 500, 600000);
    s.tempUnit = device.integer("tempUnit", 0);
    s.combine = device.byte("combineSensors");
    s.thresholds[0] = device.threshold();
    s.thresholds[1] = device.integer("thresholdHum", 1);
    s.thresholds[2] = device.integer("thresholdPres", 1);
    s.thresholds[3] = device.integer("thresholdLux", 10);
    if (s.configured && !credentials::load(wifi, s.ssid, s.password)) return false;
    if (setup == credentials::Setup::Resume) {
        Store writable("security", true);
        if (!credentials::completeSetup(writable)) return false;
    }
    s.port = ha.integer("port", 1883);
    s.mqtt = ha.byte("activate") && ha.read("ip", s.broker) && s.broker[0] &&
             s.port > 0 && s.port <= 65535;
    ha.read("user", s.user);
    ha.read("pwd", s.secret);
    return true;
}

static void bootFailed() {
    if (mode == Mode::Validating) {
        ESP_LOGE("boot", "Startup validation failed, requesting rollback");
        pandacore::ota::reject_running();
        ESP_LOGE("boot", "No usable rollback image");
        // Keep the application notification target alive if rollback cannot reboot.
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// Do not open an unattended setup network when the installed credentials are damaged.
// This restricted path needs both the button and access to the serial console.
static bool repairSettings() {
    policy::Button button;
    ESP_LOGE("boot", "Invalid settings. Hold the button for five seconds and release for local repair");
    while (!button.releasedAfterHold(!gpio_get_level(GPIO_NUM_0), esp_timer_get_time()))
        vTaskDelay(pdMS_TO_TICKS(50));
    settings.configured = false;
    settings.recovery = true;
    settings.accessLog = false;
    settings.logLevel = 0;
    settings.ssid[0] = settings.password[0] = 0;
    if (!settings.name[0]) strcpy(settings.name, "PandaGarage");
    // RF has not started yet. Enable the hardware entropy source for this draw only.
    uint32_t random[4];
    bootloader_random_enable();
    esp_fill_random(random, sizeof(random));
    bootloader_random_disable();
    snprintf(settings.repairKey, sizeof(settings.repairKey), "%08lx%08lx",
             (unsigned long)random[0], (unsigned long)random[1]);
    ESP_LOGW("boot", "Temporary WPA2 setup key: %s", settings.repairKey);
    settings.replaceAdmin = !policy::validToken(settings.token);
    if (!settings.replaceAdmin) return true;
    char password[17];
    snprintf(password, sizeof(password), "%08lx%08lx",
             (unsigned long)random[2], (unsigned long)random[3]);
    ESP_LOGW("boot", "Replacement admin password on successful setup: %s", password);
    return hashPassword(password, settings.token);
}

extern "C" void app_main() {
    esp_log_level_set("*", ESP_LOG_WARN);
    application = xTaskGetCurrentTaskHandle();
    if (pandacore::ota::pending_verification()) mode = Mode::Validating;
    if (!layoutValid()) {
        ESP_LOGE("boot", "Incompatible flash layout. Install the HW-2 factory image over USB.");
        return bootFailed();
    }
    gpio_config_t button{};
    button.pin_bit_mask = 1ULL << GPIO_NUM_0;
    button.mode = GPIO_MODE_INPUT;
    button.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&button));
    // Never auto-erase an existing installation on an NVS error.
    if (nvs_flash_init() != ESP_OK || psa_crypto_init() != PSA_SUCCESS) {
        ESP_LOGE("boot", "Cannot read device settings. Controller disabled.");
        return bootFailed();
    }
    if (!initStorage()) ESP_LOGW("boot", "Log storage unavailable");
    {
        Store journal("pgReset");
        if (!policy::resumeReset(journal, factoryReset)) {
            ESP_LOGE("boot", "Reset recovery blocked. Check log storage and NVS, then reboot.");
            return bootFailed();
        }
    }
    uint8_t marker;
    if (!Store("pgBackup").optionalByte("bank", marker)) return bootFailed();
    auto verifyNetwork = [](uint8_t candidate) {
        // No service or actuator runs with an unconfirmed configuration.
        Store wifi("wifi", false, candidate);
        char ssid[33]{}, password[65]{};
        if (!credentials::load(wifi, ssid, password)) return false;
        startNetwork(true);
        return testNetwork(ssid, password);
    };
    if (!backup::resolve(marker, activateBank, verifyNetwork, Store::active)) return bootFailed();
    if (marker & backup::trial) esp_restart();
    if (marker & backup::purgeAccess) {
        if (disableAccessLog()) activateBank(Store::active);
        else ESP_LOGW("boot", "Access history cleanup pending");
    }
    if (!loadSettings()) {
        if (mode == Mode::Validating || !repairSettings()) return bootFailed();
    } else {
        // Remove stale credentials after a successful switch or an abandoned trial.
        for (auto ns : {"wifi", "deviceSettings", "haSettings", "security"}) {
            const auto other = Store::active ^ 1;
            if (Store(ns, false, other).populated() && !Store(ns, true, other).clear())
                ESP_LOGW("boot", "Inactive settings cleanup pending");
        }
        loadNetworkRequest();
    }
    TaskHandle_t controller = nullptr;
    if (settings.configured) {
        PandaHCP::Config config;
        config.address = settings.bus.address;
        config.gateway = settings.bus.gateway;
        config.expert = settings.bus.expert;
        config.pauseEnabled = settings.pause;
        config.cacheNamespace = Store::bank("deviceSettings");
        config.updating = busy;
        config.onChange = wakeApplication;
        config.log = [](const char *message, bool warning) {
            recordLog("HCP", message, warning ? 3 : 2);
            if (warning) ESP_LOGW("garage", "%s", message);
            else ESP_LOGI("garage", "%s", message);
        };
        if (!PandaHCP::begin(config) || !(controller = xTaskGetHandle("HcpTask"))) {
            ESP_LOGE("boot", "Controller initialization failed");
            return bootFailed();
        }
    }
    startNetwork();
    startLogs();
    startServer();
    if (settings.configured) startPeripherals();
    if (settings.configured && settings.mqtt) startMqtt();
    policy::Button recovery;
    if (mode == Mode::Running) recordLog("BOOT", "PandaGarage ready", 2);
    vTaskPrioritySet(nullptr, 6);
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
    const auto started = esp_timer_get_time();
    int64_t lastSample = started, lastPoll = 0;
    policy::Progress progress(started);
    bool previousReady = false, previousStopReady = false, previousLate = false;
    bool alive = !controller;

    HcpHint previous = HcpHint::Unknown;
    int64_t heartbeat = 0;
    while (mode != Mode::Restarting) {
        const int64_t now = esp_timer_get_time();
        if (now - lastSample >= policy::second) {
            runtime::sample(runtime::Main);
            if (controller) {
                runtime::sample(runtime::Controller, controller);
                alive = progress.sample(PandaHCP::progress(), now);
            }
            runtime::measure(now);
            lastSample = now;
        }
        // Keep the watchdog armed if the controller stops being scheduled.
        if (!controller || mode == Mode::Validating || progress.responsive(now))
            esp_task_wdt_reset();
        if (mode == Mode::Validating) {
            const auto elapsed = now - started;
            const bool http = elapsed >= policy::validationWindow && serverReady();
            auto decision = policy::validate(elapsed, http, alive, !controller || PandaHCP::driverReady());
            if (decision == policy::Boot::Reject) return bootFailed();
            if (decision == policy::Boot::Accept) {
                if (pandacore::ota::confirm_running() != ESP_OK) return bootFailed();
                mode = Mode::Running;
                recordLog("BOOT", "Firmware validated", 2);
            }
        }
        if (settings.recovery && now - started >= policy::recoveryWindow) restartSoon();
        if (settings.configured && !busy() &&
            recovery.releasedAfterHold(!gpio_get_level(GPIO_NUM_0), now)) requestNetwork();
        if (settings.configured && !busy()) {
            if (lastPoll && now - lastPoll > runtime::maxPollGap)
                runtime::maxPollGap = now - lastPoll;
            lastPoll = now;
            PandaHCP::poll();
            auto door = PandaHCP::state(true);
            auto hint = door.hint;
            bool changed = door.changed || hint != previous || door.commandReady != previousReady ||
                           door.stopReady != previousStopReady || door.latePoll != previousLate;
            previousLate = door.latePoll;
            previousStopReady = door.stopReady;
            previousReady = door.commandReady;
            if (changed) doorChanged();
            if (changed || now >= heartbeat) {
                sendEvents();
                heartbeat = now + 10000000;
            }
            previous = hint;
        } else lastPoll = 0;
        // Door transitions and restart requests wake immediately. The timeout services
        // physical input, diagnostics, and the watchdog even without a drive.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
    }
    esp_task_wdt_delete(nullptr);
    vTaskDelay(pdMS_TO_TICKS(restartDelay.load()));
    if (settings.configured) {
        PandaHCP::preparePause();
        PandaHCP::stopForRestart();
    }
    esp_restart();
}
