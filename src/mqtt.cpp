#include "app.h"
#include "policy.h"
#include "runtime.h"
#include "input.h"
#include "home_assistant.h"
#include <atomic>
#include <cmath>
#include <ctime>
#include <esp_log.h>
#include "pandacore/mqtt.hpp"
#include <freertos/queue.h>
#include <string>

namespace {
esp_mqtt_client_handle_t client;
std::string base;
std::atomic<bool> connected{false};
ha::Refresh refresh;
std::atomic<bool> disconnected{}, dirty{};
std::atomic<uint32_t> session{};
struct Ack { int id; bool accepted; uint32_t session; bool published; };
QueueHandle_t replies;
ha::ControlSubscriptions controls;
std::atomic<int> progress{-1};
std::atomic<TaskHandle_t> owner{};
void wakePublisher() {
    if (auto task = owner.load()) xTaskNotifyGive(task);
}
struct LogEntry {
    char tag[24]{}, message[128]{};
    int level = 0;
    uint32_t revision = 0;
};
LogEntry latestLog;
portMUX_TYPE logLock = portMUX_INITIALIZER_UNLOCKED;

bool publish(const std::string &topic, const char *value, int qos = 0) {
    return esp_mqtt_client_enqueue(client, topic.c_str(), value, 0, qos, true, true) >= 0;
}

bool changed(policy::Retained &cache, const char *path, const char *value, bool first, int qos = 0) {
    return cache.update(value, first, [&](const char *v) { return publish(base + path, v, qos); });
}

bool discover(const ha::Entity &entity, const pandacore::discovery::DeviceInfo &device) {
    const auto topic = ha::discoveryTopic(settings.name, entity);
    if (!strcmp(entity.id, "update")) {
        const auto payload = ha::firmwareDiscovery(entity, settings.name, base, device);
        return !payload.empty() && publish(topic, payload.c_str());
    }
    JsonDocument doc;
    if (!ha::describe(doc, entity, settings.name, base)) return false;
    if (!strcmp(entity.id, "cover")) {
        auto info = doc["dev"].as<JsonObject>();
        info["mf"] = device.manufacturer;
        info["mdl"] = device.model;
        info["sw"] = device.sw_version;
        info["hw"] = device.hw_version;
        info["sn"] = device.serial_number;
        if (!device.configuration_url.empty()) info["cu"] = device.configuration_url;
    }
    std::string payload;
    return !doc.overflowed() && serializeJson(doc, payload) && publish(topic, payload.c_str());
}

bool discoverAll(ha::Discovery &sent) {
    static const ha::Entity entities[] = {
        {"cover", "cover", "Door", nullptr, "garage"},
        {"light", "light", "Light"},
        {"button", "vent", "Vent Position"},
        {"button", "half", "Half Position"},
        {"button", "toggle", "Toggle Door"},
        {"button", "restart", "Restart", nullptr, "restart"},
        {"update", "update", "Firmware Update"},
        {"sensor", "latest_log", "Latest Log Entry"},
        {"binary_sensor", "drive_hint", "Drive Hint"},
        {"sensor", "temp", "Temperature", settings.tempUnit ? "°F" : "°C", "temperature"},
        {"sensor", "humidity", "Humidity", "%", "humidity"},
        {"sensor", "pressure", "Pressure", "hPa", "pressure"},
        {"sensor", "lux", "Lux", "lx", "illuminance"},
        {"sensor", "door_cycles", "Door Cycles", "cycles"},
        {"sensor", "operating_hours", "Operating Hours", "h", "duration"},
        {"sensor", "last_fault", "Last Stored Fault"},
        {"sensor", "drive_model", "Drive Model"},
        {"sensor", "co2", "CO2", "ppm", "carbon_dioxide"},
        {"sensor", "eco2", "eCO2", "ppm"},
        {"sensor", "tvoc", "TVOC", "ppb"},
    };
    static_assert(std::size(entities) + 6 <= 32);
    char url[sizeof("http://255.255.255.255/settings")]{};
    esp_netif_ip_info_t info{};
    if (station && esp_netif_get_ip_info(station, &info) == ESP_OK && info.ip.addr)
        snprintf(url, sizeof(url), "http://" IPSTR "/settings", IP2STR(&info.ip));
    const pandacore::discovery::DeviceInfo device{
        "DNO Labs", "PandaGarage Controller", settings.serial, firmwareVersion(), settings.hardware, url
    };
    bool ok = true;
    unsigned index = 0;
    for (const auto &entity : entities) {
        if (ha::enabled(entity.id, settings.external)) {
            ok &= sent.attempt(index++, [&] { return discover(entity, device); });
        } else {
            // Clear retained values and discovery for previously configured accessories.
            const auto path = base + "/" + entity.id;
            ok &= sent.attempt(index++, [&] { return publish(path + "/availability", "offline", 1); });
            ok &= sent.attempt(index++, [&] { return publish(path + "/state", "", 1); });
            ok &= sent.attempt(index++, [&] {
                return publish(ha::discoveryTopic(settings.name, entity), "", 1);
            });
        }
    }
    return ok;
}

// Only the publisher mutates this table. A SUBACK may arrive while subscribe() is returning.
bool subscriptions(uint32_t generation, bool reset, int64_t now) {
    static ha::DriveBirth birth;
    static constexpr const char *topics[] = {
        "/cover/set", "/cover/position/set", "/light/switch", "/vent/set", "/half/set",
        "/toggle/set", "/restart/set", "homeassistant/status"
    };
    static ha::Subscription slots[std::size(topics)];
    if (reset) for (auto &slot : slots) slot = {};
    Ack ack;
    while (xQueueReceive(replies, &ack, 0)) {
        if (ack.session != generation) continue;
        if (ack.published) birth.acknowledge(ack.session, ack.id);
        else ha::acknowledgeSubscription(slots, ack.id, ack.accepted, now);
    }
    const bool ready = birth.ready(generation, now, [] {
        return esp_mqtt_client_enqueue(client, (base + "/drive/status").c_str(),
                                       "offline", 0, 1, true, true);
    }, [] { return esp_mqtt_client_disconnect(client) == ESP_OK; });
    for (unsigned i = 0; i < std::size(topics); ++i) {
        auto &slot = slots[i];
        if (slot.needsRequest(now)) {
            const std::string topic = topics[i][0] == '/' ? base + topics[i] : topics[i];
            slot.sent(esp_mqtt_client_subscribe(client, topic.c_str(), 0), now);
        }
    }
    if (ready && controls.update(generation, slots)) dirty = true;
    return ready;
}

void handle(void *, esp_event_base_t, int32_t event, void *data) {
    auto *msg = static_cast<esp_mqtt_event_t *>(data);
    runtime::sample(runtime::Mqtt);
    if (event == MQTT_EVENT_DISCONNECTED) {
        if (connected.exchange(false)) recordLog("MQTT", "Disconnected from Home Assistant", 4);
        disconnected = true;
        wakePublisher();
    }
    if (event == MQTT_EVENT_CONNECTED) {
        ++session;
        recordLog("MQTT", "Connected to Home Assistant", 2);
        refresh.requested = true;
        connected = true;
        wakePublisher();
    }
    if (event == MQTT_EVENT_DELETED) {
        // Even a retained QoS 0 message can expire after enqueue succeeded.
        // Coalesce losses into the same rate-limited refresh as HA restarts.
        refresh.requested = true;
        wakePublisher();
    }
    if (event == MQTT_EVENT_PUBLISHED) {
        Ack ack{msg->msg_id, true, session.load(), true};
        xQueueSend(replies, &ack, 0);
        wakePublisher();
    }
    if (event == MQTT_EVENT_SUBSCRIBED) {
        const bool ok = msg->data && msg->data_len == 1 && uint8_t(msg->data[0]) < 0x80 &&
                        (!msg->error_handle || msg->error_handle->error_type != MQTT_ERROR_TYPE_SUBSCRIBE_FAILED);
        Ack ack{msg->msg_id, ok, session.load(), false};
        xQueueSend(replies, &ack, 0); // Missing acknowledgements time out.
        if (!ok) ESP_LOGW("mqtt", "Subscription refused, retrying");
        wakePublisher();
    }
    // Never act on retained commands or partially received messages.
    if (event != MQTT_EVENT_DATA || busy() || msg->retain || !pandacore::mqtt::complete_message(*msg))
        return;
    std::string_view topic(msg->topic, msg->topic_len), value(msg->data, msg->data_len);
    if (topic == "homeassistant/status" && value == "online") {
        refresh.requested = true;
        wakePublisher();
        return;
    }
    if (topic.substr(0, base.size()) != base) return;
    topic.remove_prefix(base.size());
    if (!connected || !controls.allows(session.load(), topic, value)) return;
    bool accepted = false;
    if (topic == "/cover/set") {
        if (value == "open") accepted = PandaHCP::openDoor();
        if (value == "close") accepted = PandaHCP::closeDoor();
        if (value == "stop") accepted = PandaHCP::stopDoor();
    } else if (topic == "/cover/position/set") {
        const int position = number(value, 100);
        if (position >= 0) accepted = PandaHCP::setPosition(position);
    } else if (topic == "/light/switch") {
        if (value == "ON" || value == "OFF") accepted = PandaHCP::turnLight(value == "ON");
    } else if (value == "PRESS") {
        if (topic == "/vent/set") accepted = PandaHCP::ventilationPositionDoor();
        if (topic == "/half/set") accepted = PandaHCP::halfPositionDoor();
        if (topic == "/toggle/set") accepted = PandaHCP::toggleDoor();
        if (topic == "/restart/set") restartSoon();
    }
    if (accepted) {
        char message[64];
        snprintf(message, sizeof(message), "%.*s %.*s", int(topic.size()), topic.data(),
                 int(value.size()), value.data());
        recordLog("MQTT", message);
    }
}
} // namespace

static void publisher(void *);

void startMqtt() {
    if (!validName(settings.name)) return;
    base = std::string("pandagarage/") + settings.name;
    const auto status = base + "/status";
    esp_mqtt_client_config_t config{};
    config.broker.address.hostname = settings.broker;
    config.broker.address.port = settings.port;
    config.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
    config.credentials.client_id = settings.name;
    config.network.disable_auto_reconnect = true;
    if (*settings.user) {
        config.credentials.username = settings.user;
        config.credentials.authentication.password = settings.secret;
    }
    config.session.last_will.topic = status.c_str();
    config.session.last_will.msg = "offline";
    config.session.last_will.retain = true;
    config.session.last_will.qos = 1;
    config.outbox.limit = 16384;
    config.task.stack_size = 8192;
    config.task.priority = 5;
    replies = xQueueCreate(12, sizeof(Ack));
    if (!replies) return;
    client = esp_mqtt_client_init(&config);
    if (!client || esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, handle, nullptr) != ESP_OK ||
        xTaskCreatePinnedToCore(publisher, "publisher", 6144, nullptr, 4, nullptr, 0) != pdPASS)
        ESP_LOGE("mqtt", "Could not start MQTT");
}

static void diagnostics(bool first) {
    static uint64_t statsAt = 0, faultAt = 0;
    static policy::Retained cycles, hours, model, faultState;
    auto stats = PandaHCP::driveStatistics();
    if (first || statsAt != stats.receivedAt) {
        bool ok = changed(cycles, "/door_cycles/state",
                          stats.receivedAt ? std::to_string(stats.doorCycles).c_str() : "None", first);
        ok &= changed(hours, "/operating_hours/state",
                      stats.receivedAt ? std::to_string(stats.operatingHours).c_str() : "None", first);
        statsAt = ok ? stats.receivedAt : UINT64_MAX;
    }
    const char *current = PandaHCP::driveModel();
    changed(model, "/drive_model/state", current && *current ? current : "unknown", first);
    auto fault = PandaHCP::lastFault();
    if (first || faultAt != fault.receivedAt) {
        JsonDocument doc;
        if (fault.present) {
            char code[3];
            snprintf(code, sizeof(code), "%02X", unsigned(fault.code));
            doc["state"] = code;
            doc["code"] = fault.code;
            doc["detail"] = fault.detail;
            doc["description"] = ha::faultDescription(fault.code);
            if (fault.driveTime[0]) doc["driveTime"] = fault.driveTime;
            else doc["driveTime"] = nullptr;
        } else {
            doc["state"] = fault.receivedAt ? "none" : "unknown";
            for (auto key : {"code", "detail", "description", "driveTime"}) doc[key] = nullptr;
        }
        std::string text;
        if (!doc.overflowed() && serializeJson(doc, text) &&
            changed(faultState, "/last_fault/state", text.c_str(), first))
            faultAt = fault.receivedAt;
        else faultAt = UINT64_MAX;
    }
}

bool mqttConnected() { return connected.load(); }
void updateProgress(int percent) {
    progress = percent;
    if (connected) wakePublisher();
}

void rememberLog(const char *source, const char *message, int level) {
    LogEntry entry;
    strlcpy(entry.tag, source, sizeof(entry.tag));
    strlcpy(entry.message, message, sizeof(entry.message));
    entry.level = level;
    portENTER_CRITICAL(&logLock);
    entry.revision = latestLog.revision + 1;
    latestLog = entry;
    portEXIT_CRITICAL(&logLock);
}

static void publishLog(bool first) {
    static uint32_t sent = 0;
    portENTER_CRITICAL(&logLock);
    const auto entry = latestLog;
    portEXIT_CRITICAL(&logLock);
    if (first) sent = 0;
    if (!entry.level || sent == entry.revision) return;
    const char *level = entry.level == 1 ? "debug" : entry.level == 2 ? "info" :
                        entry.level == 3 ? "warning" : "error";
    JsonDocument doc;
    doc["message"] = static_cast<const char *>(entry.message);
    doc["tag"] = static_cast<const char *>(entry.tag);
    doc["level"] = level;
    std::string text;
    if (!doc.overflowed() && serializeJson(doc, text) &&
        publish(base + "/log/attributes", text.c_str()) &&
        publish(base + "/log/state", (std::string(level) + " - " + entry.message).c_str()))
        sent = entry.revision;
}

void doorChanged() {
    if (connected && !dirty.exchange(true)) wakePublisher();
}

static bool publishDoor(bool first) {
    static policy::Retained hintState, cover, position, light, drive;
    const auto door = PandaHCP::state();
    const auto hint = door.hint;
    const bool live = hint != HcpHint::Unknown;
    bool ok = changed(hintState, "/drive_hint/state",
                      !live ? "None" : hint == HcpHint::On ? "ON" : "OFF", first, 1);
    if (first) drive = {};
    if (live) {
        char pct[12];
        snprintf(pct, sizeof(pct), "%d", policy::percent(door.currentPosition));
        ok &= changed(cover, "/cover/state", door.coverState, first);
        ok &= changed(position, "/cover/position", pct, first);
        ok &= changed(light, "/light/state", door.lightOn ? "ON" : "OFF", first);
    } else {
        cover = position = light = {};
    }
    const bool ready = live && door.commandReady && controls.ready(session.load()) && !busy();
    if (!ready || ok) ok &= changed(drive, "/drive/status", ready ? "online" : "offline", first);
    return ok;
}

static void publishFirmware(bool first) {
    static release::Status status, sent;
    static int sentPercent = -2;
    if (!busy() && networkOnline() && std::time(nullptr) >= 1700000000) status = release::updateStatus();
    const int percent = progress.load();
    if (first) sentPercent = -2;
    if (percent == sentPercent && status.installing == sent.installing &&
        status.latestVersion == sent.latestVersion) return;
    const auto payload = status.payload(firmwareVersion(), percent);
    if (publish(base + "/update/state", payload.c_str())) {
        sent = status;
        sentPercent = percent;
    }
}

// Only this task writes the retained-state caches.
static void pollMqtt(bool first) {
    static policy::Retained online;
    changed(online, "/status", "online", first, 1);
    publishFirmware(first);
    publishLog(first);
    static TickType_t last = 0;
    const auto now = xTaskGetTickCount();
    if (first || now - last >= pdMS_TO_TICKS(1000)) {
        diagnostics(first);
        last = now;
    }
    if ((dirty.exchange(false) || first) && !publishDoor(first)) dirty = true;
    publishSensorSnapshot(first);
}

static void publisher(void *) {
    owner = xTaskGetCurrentTaskHandle();
    policy::Backoff retry;
    ha::ClientWorker worker;
    int64_t nextDiscovery = 0, nextSample = 0;
    uint32_t active = 0;
    ha::Discovery sent;
    bool discovering = false, paused = false;
    for (;;) {
        const auto now = esp_timer_get_time();
        const bool lost = disconnected.exchange(false);
        if ((lost || !connected) && worker.recover(lost,
                [] { return esp_mqtt_client_get_state(client) == MQTT_CLIENT_STATE_NOT_STARTED; },
                [] { return esp_mqtt_client_stop(client) == ESP_OK; })) {
            // A stopped worker has discarded the previous connection's outbox.
            xQueueReset(replies);
            retry.failed(now);
        } else if (lost && worker.started) {
            disconnected = true;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (connected) {
            retry.reset();
            const auto generation = session.load();
            const bool reset = generation != active;
            if (reset) refresh.due = 0;
            active = generation;
            if (!subscriptions(active, reset, now)) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
                continue;
            }
            if (paused != busy()) {
                paused = busy();
                dirty = true;
            }
            const bool first = refresh.take(now);
            if (first) {
                sent = {};
                discovering = true;
                nextDiscovery = now;
            }
            if (discovering && now >= nextDiscovery) {
                discovering = !discoverAll(sent);
                nextDiscovery = now + 5 * policy::second;
            }
            pollMqtt(first);
        } else if (!worker.started && now >= retry.due && !busy() && networkOnline()) {
            runtime::resetMqttSample();
            auto result = esp_mqtt_client_start(client);
            if (result == ESP_OK) {
                worker.started = true;
                nextDiscovery = 0;
            } else retry.failed(now);
        }
        if (now >= nextSample) {
            runtime::sample(runtime::Publisher);
            nextSample = now + 5 * policy::second;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(connected ? 250 : 1000));
    }
}

bool publishSensor(const char *id, float value, bool first, float threshold) {
    static ha::SensorReading readings[] = {{"temp"}, {"humidity"}, {"pressure"}, {"lux"},
                                           {"co2"}, {"eco2"}, {"tvoc"}};
    for (auto &r : readings) {
        if (strcmp(r.id, id)) continue;
        return r.update(value, threshold, first, esp_timer_get_time(), [&](const char *suffix, const char *v) {
            return publish(base + "/" + id + suffix, v);
        });
    }
    return false;
}
