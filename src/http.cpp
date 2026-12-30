#include "app.h"
#include "policy.h"
#include "recovery.h"
#include "wifi_settings.h"
#include "webui.h"
#include "captive_dns.h"
#include "events.h"
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include "runtime.h"
#include "input.h"
#include "backup.h"
#include "pandacore/http.hpp"
#include "pandacore/pandacore.hpp"
#include "pandacore/github_ota_http.hpp"
#include "release.h"
#include <optional>
#include <ctime>
#include <atomic>
#include <cmath>
#include <memory>
#include <esp_http_server.h>
#include "storage.h"
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>
#include <mdns.h>
#include <string>
#include <utility>

namespace {
httpd_handle_t server;
bool assetsValid = false;
using Request = httpd_req_t *;
using std::string_view;

esp_err_t json(Request req, const char *body, const char *status = "200 OK") {
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return pandacore::http::json(req, body);
}

esp_err_t reply(Request req, const JsonDocument &doc) {
    std::string body;
    if (doc.overflowed() || !serializeJson(doc, body))
        return json(req, "{}", "500 Internal Server Error");
    return json(req, body.c_str());
}

esp_err_t invalid(Request req) {
    return json(req, R"({"status":"invalid"})", "400 Bad Request");
}

esp_err_t pendingReset(Request req) {
    return json(req, R"({"error":"factory_reset_pending"})", "423 Locked");
}

esp_err_t maintenanceBusy(Request req) {
    return json(req, R"({"error":"motion_or_maintenance_pending"})", "409 Conflict");
}

esp_err_t saved(Request req, bool ok) {
    if (!ok) return json(req, R"({"error":"write_failed"})", "500 Internal Server Error");
    return json(req, R"({"status":"saved"})");
}

esp_err_t finishSave(Request req, bool ok) {
    finishMaintenance(ok);
    return saved(req, ok);
}

bool matches(const char *token) {
    if (strlen(token) != 64) return false;
    unsigned diff = 0;
    for (int i = 0; i < 64; ++i) diff |= token[i] ^ settings.token[i];
    return diff == 0;
}

pandacore::Sessions sessions;
constexpr uint32_t sessionSeconds = 12 * 60 * 60;

bool adminRequest(Request req) {
    char token[65];
    if (httpd_req_get_hdr_value_str(req, "Authorization", token, sizeof(token)) != ESP_OK) return false;
    const string_view header(token);
    return header.starts_with("Bearer ") ? sessions.valid(header.substr(7)) : matches(token);
}

bool authorized(Request req) {
    return !settings.auth || adminRequest(req);
}

void describeDoor(JsonObject out, const PandaHCP::DoorState &door, HcpHint hint) {
    const bool live = hint != HcpHint::Unknown;
    out["state"] = live ? door.translatedState : "not connected";
    out["statusFresh"] = live;
    out["commandReady"] = door.commandReady;
    out["stopReady"] = door.stopReady;
    out["latePoll"] = door.latePoll;
    if (live) out["actuatorHint"] = hint == HcpHint::On;
    out["position_current"] = policy::percent(door.currentPosition);
    out["position_target"] = policy::percent(door.targetPosition);
    out["moving"] = live && door.moving();
    out["light"] = door.lightOn;
}

esp_err_t control(Request req, const Form &form) {
    char source[8];
    if (httpd_req_get_hdr_value_str(req, "X-Access-Source", source, sizeof(source)) != ESP_OK ||
        (strcmp(source, "api") && strcmp(source, "webui")))
        return json(req, R"({"status":"unauthorized"})", "401 Unauthorized");
    if (!form.get("action")) return invalid(req);
    const string_view action = form.get("action");
    bool accepted;
    if (action == "open") accepted = PandaHCP::openDoor();
    else if (action == "close") accepted = PandaHCP::closeDoor();
    else if (action == "stop") accepted = PandaHCP::stopDoor();
    else if (action == "half") accepted = PandaHCP::halfPositionDoor();
    else if (action == "vent") accepted = PandaHCP::ventilationPositionDoor();
    else if (action == "light") {
        const char *state = form.get("state");
        if (!state) accepted = PandaHCP::toggleLight();
        else if (!strcmp(state, "on") || !strcmp(state, "1")) accepted = PandaHCP::turnLight(true);
        else if (!strcmp(state, "off") || !strcmp(state, "0")) accepted = PandaHCP::turnLight(false);
        else return invalid(req);
    } else if (action == "position" && form.get("position")) {
        int position = number(form.get("position"), 100);
        if (position < 0) return invalid(req);
        accepted = PandaHCP::setPosition(position);
    } else return invalid(req);
    if (accepted) recordLog(source, form.get("action"));
    return accepted ? json(req, R"({"status":"ok"})")
                    : json(req, R"({"status":"hcp_unavailable_or_busy"})", "503 Service Unavailable");
}

// The HTTP task only accepts clients. All sends and async completions run
// on a separate worker, so a full control mailbox can still be drained.
constexpr int maxStreams = 3;
constexpr uint32_t doorEvent = 1, sensorEvent = 2, uploadEvent = 4, acceptedEvent = 8;
QueueHandle_t incoming;
SemaphoreHandle_t streamSlots;
TaskHandle_t eventWorker;
std::atomic<int> uploadPercent{-1};

void closeStream(Request &stream) {
    shutdown(httpd_req_to_sockfd(stream), SHUT_RDWR);
    httpd_req_async_handler_complete(stream);
    stream = nullptr;
    xSemaphoreGive(streamSlots);
}

void events(void *) {
    Request streams[maxStreams]{};
    std::string payload;
    payload.reserve(768);
    JsonDocument doc;
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, portMAX_DELAY);
        for (auto &stream : streams) {
            if (!stream && xQueueReceive(incoming, &stream, 0)) bits |= doorEvent | sensorEvent;
        }
        auto send = [&] {
            for (auto &stream : streams) {
                if (stream && httpd_resp_send_chunk(stream, payload.data(), payload.size()) != ESP_OK)
                    closeStream(stream);
            }
        };
        if (bits & uploadEvent) {
            const int pct = uploadPercent.load();
            payload = "event: ota-progress\ndata: ";
            payload += pct < 0 ? "error" : std::to_string(pct);
            payload += "\n\n";
            send();
        }
        if ((bits & (doorEvent | sensorEvent)) && (streams[0] || streams[1] || streams[2])) {
            doc.clear();
            if (bits & doorEvent) {
                const auto door = PandaHCP::state();
                describeDoor(doc["door"].to<JsonObject>(), door, door.hint);
            }
            if (bits & sensorEvent) describeSensors(doc["sensor"].to<JsonObject>());
            if (encodeEvent("door", doc, payload)) send();
        }
        runtime::sample(runtime::Events);
    }
}

esp_err_t subscribe(Request req) {
    if (!xSemaphoreTake(streamSlots, 0)) return json(req, "{}", "503 Service Unavailable");
    Request stream = nullptr;
    if (httpd_req_async_handler_begin(req, &stream) != ESP_OK) {
        xSemaphoreGive(streamSlots);
        return ESP_FAIL;
    }
    httpd_resp_set_type(stream, "text/event-stream");
    httpd_resp_set_hdr(stream, "Cache-Control", "no-cache");
    // A slot is reserved before allocating a request, so the queue always fits.
    BaseType_t queued = xQueueSend(incoming, &stream, 0);
    configASSERT(queued == pdPASS);
    xTaskNotify(eventWorker, acceptedEvent, eSetBits);
    return ESP_OK;
}

const char *restartReason() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "Power on reset";
        case ESP_RST_EXT: return "External reset";
        case ESP_RST_SW: return "Software reset";
        case ESP_RST_PANIC: return "Panic reset";
        case ESP_RST_INT_WDT: return "Interrupt Watchdog reset";
        case ESP_RST_TASK_WDT: return "Task watchdog timeout";
        case ESP_RST_WDT: return "Other watchdog reset";
        case ESP_RST_BROWNOUT: return "Brownout (voltage drop)";
        default: return "Unknown reason";
    }
}

void info(JsonObject out) {
    esp_netif_ip_info_t ip{};
    esp_netif_get_ip_info(station, &ip);
    char address[20];
    snprintf(address, sizeof(address), IPSTR, IP2STR(&ip.ip));
    out["ip"] = address;
    uint8_t mac[6]{};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(address, sizeof(address), MACSTR, MAC2STR(mac));
    out["mac"] = address;
    wifi_ap_record_t ap{};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out["rssi"] = ap.rssi;
    out["name"] = settings.name;
    const char *hostname = nullptr;
    if (esp_netif_get_hostname(station, &hostname) == ESP_OK && hostname && *hostname)
        out["hostname"] = hostname;
    char mdns[MDNS_NAME_BUF_LEN + sizeof(".local")]{};
    if (mdns_hostname_get(mdns) == ESP_OK && *mdns) {
        strlcat(mdns, ".local", sizeof(mdns));
        out["mdnsHostname"] = mdns;
    }
    out["time"] = time(nullptr);
    const auto system = pandacore::system_info();
    out["uptime"] = system.uptime_us / 1000;
    out["freeHeap"] = system.free_heap;
    out["target"] = system.target;
    out["idfVersion"] = system.idf_version;
    out["bootId"] = system.boot_id;
    out["minimumFreeHeap"] = system.minimum_free_heap;
    out["restartReason"] = restartReason();
    out["version_fw"] = firmwareVersion();
    out["sn"] = settings.serial;
    out["version_hw"] = settings.hardware;
}

esp_err_t asset(Request req, string_view path) {
    if (!assetsValid) return httpd_resp_send_404(req);
    const auto *file = webui::lookup(path, settings.configured);
    if (!file) return httpd_resp_send_404(req);
    char tags[192];
    const bool unchanged = httpd_req_get_hdr_value_str(req, "If-None-Match", tags, sizeof(tags)) == ESP_OK &&
                           webui::matches(tags, file->etag);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "ETag", file->etag);
    if (unchanged) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, nullptr, 0);
    }
    const auto *embedded = pandacore::web::find(file->path.data());
    if (!embedded) return httpd_resp_send_404(req);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_type(req, embedded->mime);
    return httpd_resp_send(req, reinterpret_cast<const char *>(embedded->gzip), embedded->size);
}

using backup::flags;
using backup::options;

bool fromAccessPoint(Request req);

bool snapshot(JsonObject config) {
    Store device("deviceSettings"), ha("haSettings");
    char broker[65]{}, user[33]{}, password[65]{};
    if (!device.readable() || !ha.optionalString("ip", broker, sizeof(broker)) ||
        !ha.optionalString("user", user, sizeof(user)) ||
        !ha.optionalString("pwd", password, sizeof(password))) return false;
    config["device"]["name"] = settings.name;
    config["device"]["lang"] = settings.language;
    config["drive"]["hcpProfile"] = settings.bus.gateway ? "gateway" : "legacy";
    config["drive"]["hcpExpert"] = settings.bus.expert;
    config["drive"]["hcpAddress"] = settings.bus.address;
    config["sensors"]["thresholdTemp"] = device.threshold();
    for (auto f : flags) config[f.group][f.field] = bool(device.byte(f.key, !strcmp(f.key, "hcpPause")));
    for (auto f : options) config[f.group][f.field] = device.integer(f.key, f.initial);
    config["wifi"]["ssid"] = settings.ssid;
    config["wifi"]["pwd"] = settings.password;
    config["security"]["adminPwd"] = settings.token;
    config["security"]["useAuth"] = settings.auth;
    config["ha"]["activate"] = bool(ha.byte("activate"));
    config["ha"]["ip"] = broker;
    config["ha"]["port"] = settings.port;
    config["ha"]["user"] = user;
    config["ha"]["pwd"] = password;
    return backup::valid(config);
}

esp_err_t backupRequest(Request req, string_view action) {
    const bool exporting = action == "export";
    if (req->method != HTTP_POST || (!exporting && action != "preview" && action != "restore"))
        return httpd_resp_send_404(req);
    char type[40]{};
    // Require an explicit admin login even on installations with the UI lock off.
    const bool admin = settings.configured && adminRequest(req);
    if (!backup::permitted(settings.configured, settings.recovery,
                           !settings.configured && fromAccessPoint(req), admin, exporting) ||
        httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strcmp(type, "application/json")) {
        json(req, "{}", "403 Forbidden");
        return ESP_FAIL;
    }
    if (!req->content_len || req->content_len > 4096) {
        httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "Invalid size");
        return ESP_FAIL;
    }
    std::unique_ptr<char[]> body(new(std::nothrow) char[req->content_len]);
    auto now = [] { return esp_timer_get_time(); };
    if (!body || !policy::receive(body.get(), req->content_len, now() + 5 * policy::second,
        [req](char *p, size_t n) { return httpd_req_recv(req, p, n); }, now)) return ESP_FAIL;
    JsonDocument input, output;
    if (deserializeJson(input, body.get(), req->content_len, DeserializationOption::NestingLimit(5)) ||
        !input.is<JsonObject>()) return invalid(req);
    if (exporting) {
        output["schema"] = 1;
        output["hardware"] = "HW-2";
        output["firmware"] = firmwareVersion();
        if (!snapshot(output["settings"].to<JsonObject>())) return saved(req, false);
        return reply(req, output);
    }
    const auto data = input["data"].as<JsonObjectConst>();
    if (!backup::compatible(data)) return invalid(req);
    if (action == "preview") return json(req, R"({"status":"valid"})");
    auto config = output.to<JsonObject>();
    if (settings.configured && !snapshot(config)) return saved(req, false);
    if (!backup::merge(config, data["settings"], input["groups"], !settings.configured) ||
        output.overflowed()) return invalid(req);
    const bool verify = !settings.configured || config["wifi"]["ssid"] != settings.ssid ||
                        config["wifi"]["pwd"] != settings.password;
    const bool purge = settings.accessLog && !config["device"]["logAccess"].as<bool>();
    if (purge && !storageMounted()) return saved(req, false);
    if (!claimMaintenance()) return maintenanceBusy(req);
    const auto slot = Store::active ^ 1;
    Store device("deviceSettings", true, slot), wifi("wifi", true, slot),
          ha("haSettings", true, slot), security("security", true, slot);
    if (!backup::stage(config, device, wifi, ha, security)) return finishSave(req, false);
    if (settings.configured && !PandaHCP::pauseStillIdle()) {
        finishMaintenance(false);
        return maintenanceBusy(req);
    }
    uint8_t target = verify ? Store::active | backup::trial : slot;
    if (purge) target |= backup::purgeAccess;
    if (!activateBank(target)) return finishSave(req, false);
    sessions.clear();
    const auto result = json(req, verify ? R"({"status":"trial"})" : R"({"status":"saved"})");
    finishMaintenance();
    return result;
}

void diagnosticSettings(JsonDocument &doc, bool authorized) {
    Store db("deviceSettings");
    auto sensor = doc["sensor"].as<JsonObject>();
    sensor["thresholdTemp"] = settings.thresholds[0];
    sensor["thresholdHumidity"] = settings.thresholds[1];
    sensor["thresholdPressure"] = settings.thresholds[2];
    sensor["thresholdLight"] = settings.thresholds[3];
    sensor["sensorUpdateInterval"] = settings.interval;
    auto config = doc["settings"].to<JsonObject>();
    config["name"] = settings.name;
    config["lang"] = settings.language;
    config["buzzerSet"] = bool(db.byte("buzzerSet"));
    config["buzzerTune"] = db.integer("buzzerTune", 0);
    config["buzzerOpening"] = bool(db.byte("buzzerOpening"));
    config["buzzerClosing"] = bool(db.byte("buzzerClosing"));
    config["logLevel"] = settings.logLevel;
    config["logAccess"] = settings.accessLog;
    config["useAuth"] = settings.auth;
    config["setupDone"] = settings.configured;
    config["wifiSet"] = settings.configured;
    config["haSet"] = settings.mqtt;
    if (authorized) {
        config["wifiSsid"] = settings.ssid;
        config["wifiSsidTest"] = "";
        config["haIp"] = settings.broker;
        config["haPort"] = settings.port;
    }
}

int boolean(string_view value) {
    if (value == "true" || value == "1") return 1;
    if (value == "false" || value == "0") return 0;
    return -1;
}

esp_err_t device(Request req, const Form &form) {
    const bool write = req->method == HTTP_POST;
    Store db("deviceSettings", write);
    auto bus = settings.bus;
    if (!write) {
        JsonDocument doc;
        doc["name"] = settings.name;
        doc["lang"] = settings.language;
        doc["hcpProfile"] = bus.gateway ? "gateway" : "legacy";
        doc["hcpExpert"] = bus.expert;
        doc["hcpAddress"] = bus.address;
        doc["thresholdTemp"] = db.threshold();
        for (auto f : flags) doc[f.field] = bool(db.byte(f.key, !strcmp(f.key, "hcpPause")));
        for (auto f : options) doc[f.field] = db.integer(f.key, f.initial);
        return reply(req, doc);
    }
    const auto name = form.get("name"), lang = form.get("lang");
    if ((name && !validName(name)) || (lang && strlen(lang) != 2) ||
        !bus.apply(form.get("hcpProfile"), form.get("hcpAddress"), form.get("hcpExpert")))
        return invalid(req);
    for (auto f : flags)
        if (auto v = form.get(f.field); v && boolean(v) < 0) return invalid(req);
    for (auto f : options)
        if (auto v = form.get(f.field); v && number(v, f.max) < f.min) return invalid(req);
    float value = 0;
    if (auto v = form.get("thresholdTemp")) {
        char *end;
        value = strtof(v, &end);
        if (!*v || *end || !std::isfinite(value) || value < 0) return invalid(req);
    }
    if (!claimMaintenance()) return maintenanceBusy(req);
    const auto access = form.get("logAccess");
    const bool disableAccess = access && !boolean(access) && (settings.accessLog || storageMounted());
    if (disableAccess && !storageMounted()) return finishSave(req, false);
    if (form.get("thresholdTemp")) db.setThreshold(value);
    db.setByte("hcpBus", bus.packed());
    db.set("name", name);
    db.set("lang", lang);
    for (auto f : flags)
        if (auto v = form.get(f.field)) db.setByte(f.key, boolean(v));
    for (auto f : options)
        if (auto v = form.get(f.field)) db.setInt(f.key, number(v, f.max));
    if (!db.commit()) return finishSave(req, false);
    if (disableAccess && !disableAccessLog())
        return finishSave(req, false);
    return finishSave(req, true);
}

esp_err_t configure(Request req, string_view path, const Form &form) {
    JsonDocument doc;
    const auto pwd = form.get("pwd");
    const bool write = req->method == HTTP_POST;
    if (path == "device") return device(req, form);
    if (path == "security") {
        if (!write) {
            doc["useAuth"] = settings.auth;
            return reply(req, doc);
        }
        Store db("security", true);
        auto auth = form.get("useAuth");
        if (auth && boolean(auth) < 0) return invalid(req);
        char token[65];
        if (pwd && *pwd && !hashPassword(pwd, token)) return invalid(req);
        if (!claimMaintenance()) return maintenanceBusy(req);
        if (pwd && *pwd) db.set("adminPwd", token);
        if (auth) db.setByte("useAuth", boolean(auth));
        const bool ok = db.commit();
        if (ok) sessions.clear();
        return finishSave(req, ok);
    }
    if (path == "ha") {
        if (!write) {
            doc["activate"] = settings.mqtt;
            doc["ip"] = settings.broker;
            doc["user"] = settings.user;
            doc["port"] = settings.port;
            doc["pwd"] = settings.secret;
            return reply(req, doc);
        }
        auto activate = form.get("activate"), ip = form.get("ip"),
             user = form.get("user"), port = form.get("port");
        if ((activate && boolean(activate) < 0) || (ip && strlen(ip) > 64) ||
            (user && strlen(user) > 32) || (pwd && strlen(pwd) > 63) ||
            (port && number(port, 65535) < 1)) return invalid(req);
        if (!claimMaintenance()) return maintenanceBusy(req);
        Store db("haSettings", true);
        db.set("ip", ip);
        db.set("user", user);
        db.set("pwd", pwd);
        if (port) db.setInt("port", number(port, 65535));
        if (activate) db.setByte("activate", boolean(activate));
        return finishSave(req, db.commit());
    }
    if (path == "wifi" && write) {
        auto ssid = form.get("ssid");
        if (!ssid || !*ssid || strlen(ssid) > 32 || !pwd || strlen(pwd) > 63) return invalid(req);
        return requestNetwork(ssid, pwd) ? saved(req, true) : maintenanceBusy(req);
    }
    if (path == "ap" && write) return requestNetwork() ? saved(req, true) : maintenanceBusy(req);
    return httpd_resp_send_404(req);
}

esp_err_t provision(Request req, string_view path, const Form &form) {
    static char ssid[33]{}, pwd[65]{};
    static bool tested = false;
    static char pendingName[65]{}, pendingLang[4]{};
    bool write = req->method == HTTP_POST;
    JsonDocument doc;
    if (!write && path == "/api/setup/portal") {
        doc["dnsReady"] = captive::listening.load();
        doc["dnsQueries"] = captive::queries.load();
        doc["ipv4Replies"] = captive::ipv4Replies.load();
        doc["appleReplies"] = captive::appleReplies.load();
        doc["testReplies"] = captive::testReplies.load();
        doc["sendErrors"] = captive::sendErrors.load();
        doc["appleProbes"] = captive::appleProbes.load();
        doc["redirects"] = captive::redirects.load();
        doc["landingPages"] = captive::landingPages.load();
        doc["setupPages"] = captive::setupPages.load();
        return reply(req, doc);
    }
    if (path == "/api/setup/1") {
        if (!write) {
            doc["allowRestore"] = !settings.recovery;
            doc["name"] = pendingName[0] ? pendingName : settings.name;
            return reply(req, doc);
        }
        auto name = form.get("name"), lang = form.get("lang");
        if (!name || !validName(name) || (lang && strlen(lang) != 2)) return invalid(req);
        strlcpy(pendingName, name, sizeof(pendingName));
        strlcpy(pendingLang, lang ? lang : settings.language, sizeof(pendingLang));
        return saved(req, true);
    }
    if (path == "/api/setup/2") {
        if (!write) return json(req, R"({"status":"scanning"})");
        auto network = form.get("ssid"), pass = form.get("pwd");
        tested = false;
        if (!network || !*network || strlen(network) > 32 || !pass || strlen(pass) > 63)
            return invalid(req);
        strcpy(ssid, network);
        strcpy(pwd, pass);
        return json(req, R"({"status":"ok"})");
    }
    if (!write && path == "/api/network-scan") {
        httpd_resp_set_type(req, "text/event-stream");
        uint16_t count = 0;
        if (esp_wifi_scan_start(nullptr, true) == ESP_OK) esp_wifi_scan_get_ap_num(&count);
        for (unsigned i = 0; i < count; ++i) {
            wifi_ap_record_t record{};
            if (esp_wifi_scan_get_ap_record(&record) != ESP_OK) break;
            doc["ssid"] = reinterpret_cast<char *>(record.ssid);
            doc["rssi"] = record.rssi;
            char bssid[18];
            snprintf(bssid, sizeof(bssid), MACSTR, MAC2STR(record.bssid));
            doc["bssid"] = bssid;
            doc["channel"] = record.primary;
            doc["encryption"] = record.authmode == WIFI_AUTH_OPEN ? "Open" : "Secured";
            std::string event;
            if (!encodeEvent("network-found", doc, event) ||
                httpd_resp_sendstr_chunk(req, event.c_str()) != ESP_OK) {
                esp_wifi_clear_ap_list();
                return ESP_FAIL;
            }
        }
        esp_wifi_clear_ap_list();
        auto event = "event: scan-finished\ndata: " + std::to_string(count) + "\n\n";
        httpd_resp_sendstr_chunk(req, event.c_str());
        return httpd_resp_send_chunk(req, nullptr, 0);
    }
    if (!write && path == "/api/network-test") {
        tested = testNetwork(ssid, pwd);
        httpd_resp_set_type(req, "text/event-stream");
        return httpd_resp_sendstr(req, tested ?
            "event: network-test-result\ndata: {\"status\":\"connected\"}\n\n" :
            "event: network-test-result\ndata: {\"status\":\"failed\"}\n\n");
    }
    if (tested && !write && path == "/api/setup/3") {
        info(doc.to<JsonObject>());
        doc["ssid"] = ssid;
        if (*pendingName) doc["name"] = pendingName;
        char initial[65];
        doc["pwd"] = hashPassword("admin", initial) && matches(initial) ? "admin" : "********";
        return reply(req, doc);
    }
    if (tested && write && path == "/api/setup/4") {
        // Prevent recovery timeout from restarting us halfway through committing settings.
        if (!networkOnline() || !claimMaintenance()) return saved(req, false);
        const bool ok = [&] {
            if (*pendingName) {
                Store device("deviceSettings", true);
                device.set("name", pendingName);
                device.set("lang", pendingLang);
                if (!device.commit()) return false;
            }
            if (settings.recovery && !settings.repairKey[0]) return saveWifi(ssid, pwd);
            Store db("security", true);
            if (!settings.recovery) {
                Store wifi("wifi", true);
                return credentials::provision(db, wifi, settings.token, ssid, pwd);
            }
            if (!saveWifi(ssid, pwd)) return false;
            db.set("adminPwd", settings.token);
            if (settings.replaceAdmin) db.setByte("useAuth", 1);
            return credentials::completeSetup(db);
        }();
        return finishSave(req, ok);
    }
    return invalid(req);
}

// While testing credentials both interfaces can be up. Setup is only
// available through the device's own access point.
bool fromAccessPoint(Request req) {
    sockaddr_storage local{};
    socklen_t len = sizeof(local);
    auto ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t info{};
    if (!ap || esp_netif_get_ip_info(ap, &info) != ESP_OK ||
        getsockname(httpd_req_to_sockfd(req), reinterpret_cast<sockaddr *>(&local), &len)) return false;
    if (local.ss_family == AF_INET)
        return reinterpret_cast<sockaddr_in *>(&local)->sin_addr.s_addr == info.ip.addr;
#if CONFIG_LWIP_IPV6
    if (local.ss_family == AF_INET6) {
        auto &addr = reinterpret_cast<sockaddr_in6 *>(&local)->sin6_addr;
        return IN6_IS_ADDR_V4MAPPED(&addr) && !memcmp(addr.s6_addr + 12, &info.ip.addr, 4);
    }
#endif
    return false;
}

UploadGate uploadGate;
SemaphoreHandle_t handlerLock;
std::optional<UploadDeadline> githubDeadline;
pandacore::github_ota::HttpUpdates githubUpdates(
    {release::repository, release::assetPrefix}, [] {
        pandacore::ota::Policy options;
        options.allow_boot_mismatch = true;
        options.prepare = [](const esp_app_desc_t &, void *) -> esp_err_t {
            githubDeadline.emplace(esp_timer_get_time, policy::uploadWindow, PandaHCP::pauseStillIdle);
            if (layoutValid() && beginUpdate(*githubDeadline)) {
                updateProgress(0);
                return ESP_OK;
            }
            githubDeadline.reset();
            return ESP_ERR_INVALID_STATE;
        };
        options.validate = [](const esp_partition_t &, const esp_app_desc_t &, void *) -> esp_err_t {
            return githubDeadline && githubDeadline->canStart() ? ESP_OK : ESP_ERR_INVALID_STATE;
        };
        options.finished = [](esp_err_t result, void *) {
            if (!githubDeadline) return;
            githubDeadline.reset();
            updateProgress(result == ESP_OK ? 100 : -1);
            finishMaintenance(result == ESP_OK, 3000);
        };
        return options;
    }());

// Only one transient worker is admitted. Hand off the request after creating
// the worker so allocation failure cannot strand an async socket.
void uploadTask(void *) {
    uint32_t address = 0;
    xTaskNotifyWait(0, UINT32_MAX, &address, portMAX_DELAY);
    if (auto req = reinterpret_cast<Request>(address)) {
        const auto result = installUpload(req, [](int pct) {
            updateProgress(pct);
            uploadPercent = pct;
            xTaskNotify(eventWorker, uploadEvent, eSetBits);
        });
        if (result == UploadResult::Success) json(req, R"({"status":"restarting"})");
        else {
            if (result == UploadResult::Busy) maintenanceBusy(req);
            else {
                JsonDocument error;
                error["status"] = "invalid";
                error["error"] = uploadError(result);
                std::string body;
                serializeJson(error, body);
                json(req, body.c_str(), "400 Bad Request");
            }
            shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
        }
        httpd_req_async_handler_complete(req);
        uploadGate.finish();
    }
    vTaskDelete(nullptr);
}

esp_err_t startUpload(Request req) {
    const auto result = uploadGate.start([] { return !githubUpdates.installing() && PandaHCP::canPause(); }, [&] {
        TaskHandle_t worker;
        if (xTaskCreatePinnedToCore(uploadTask, "upload", 12288,
                                    nullptr, 4, &worker, 0) != pdPASS) return false;
        Request copy = nullptr;
        const bool ok = httpd_req_async_handler_begin(req, &copy) == ESP_OK;
        static_assert(sizeof(Request) == sizeof(uint32_t));
        xTaskNotify(worker, ok ? reinterpret_cast<uint32_t>(copy) : 0, eSetValueWithOverwrite);
        return ok;
    });
    if (result == UploadGate::Result::Started) return ESP_OK;
    if (result == UploadGate::Result::Busy) maintenanceBusy(req);
    else json(req, "{}", "503 Service Unavailable");
    return ESP_FAIL; // close without draining the unconsumed body
}

esp_err_t handleRequest(Request req) {
    runtime::sample(runtime::Http);
    string_view path(req->uri);
    path = path.substr(0, path.find('?'));
    bool write = req->method == HTTP_POST;
    const bool upload = write && path == "/api/ota/fw";
    const bool github = path == "/api/ota/github";
    const bool firmwareWrite = upload || (github && write);
    if (settings.configured && write && path == "/api/logout" && !req->content_len) {
        char token[65];
        if (httpd_req_get_hdr_value_str(req, "Authorization", token, sizeof(token)) == ESP_OK &&
            string_view(token).starts_with("Bearer ")) sessions.revoke(string_view(token).substr(7));
        return json(req, R"({"status":"ok"})");
    }
    if (github && req->method == HTTP_GET) {
        if (!settings.configured || !authorized(req)) return json(req, "{}", "403 Forbidden");
        if (resetPending()) httpd_resp_set_hdr(req, "X-Reset-Pending", "1");
        if (std::time(nullptr) < 1700000000) return json(req, R"({"state":"awaiting_clock"})");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        const bool refresh = string_view(req->uri) == "/api/ota/github?refresh=1";
        return githubUpdates.status(req, refresh);
    }
    if (busy()) {
        auto result = json(req, "{}", "503 Service Unavailable");
        return firmwareWrite ? ESP_FAIL : result;
    }
    if (resetPending()) {
        httpd_resp_set_hdr(req, "X-Reset-Pending", "1");
        if (firmwareWrite || path.starts_with("/api/backup/") || (write && (path.starts_with("/api/settings/") || path == "/api/restart"))) {
            pendingReset(req);
            return ESP_FAIL; // no body drain for blocked requests
        }
    }
    if (firmwareWrite) {
        if (!settings.configured || !authorized(req)) {
            json(req, "{}", "403 Forbidden");
            return ESP_FAIL;
        }
        if (upload) return startUpload(req);
        if (uploadGate.inProgress() || !PandaHCP::canPause()) {
            maintenanceBusy(req);
            return ESP_FAIL;
        }
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return githubUpdates.install(req);
    }
    if (!settings.configured && !fromAccessPoint(req)) return json(req, "{}", "403 Forbidden");
    if (req->method == HTTP_DELETE) {
        if (!settings.configured || !authorized(req)) return json(req, "{}", "403 Forbidden");
        if (path == "/api/log/debug" || path == "/api/log/access")
            return logRequest(req, path == "/api/log/access");
        return httpd_resp_send_404(req);
    }
    if (!path.starts_with("/api/")) {
        const auto page = webui::route(settings.configured, assetsValid, path);
        if (page == webui::Page::Redirect || page == webui::Page::SetupRedirect) {
            char host[64]{}, agent[96]{};
            httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
            httpd_req_get_hdr_value_str(req, "User-Agent", agent, sizeof(agent));
            const bool apple = !write && webui::appleProbe(path, host, agent);
            if (apple) ++captive::appleProbes;
            esp_netif_ip_info_t ap{};
            if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ap) != ESP_OK)
                return ESP_FAIL;
            const webui::PortalRedirect redirect(page, IP2STR(&ap.ip), apple);
            if (!redirect.landing) {
                httpd_resp_set_status(req, "303 See Other");
                httpd_resp_set_hdr(req, "Location", redirect.location);
            }
            httpd_resp_set_type(req, "text/html; charset=utf-8");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            auto result = httpd_resp_sendstr(req, redirect.body);
            if (result == ESP_OK) {
                if (redirect.landing) ++captive::landingPages;
                else ++captive::redirects;
            }
            return result;
        }
        if (write) return httpd_resp_send_404(req);
        if (page == webui::Page::Recovery) {
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            httpd_resp_set_type(req, "text/html; charset=utf-8");
            return httpd_resp_sendstr(req, repairPage);
        }
        const auto result = asset(req, path);
        if (!settings.configured && result == ESP_OK && (path == "/captive" || path == "/captive.html"))
            ++captive::setupPages;
        return result;
    }
    if (path.starts_with("/api/backup/")) return backupRequest(req, path.substr(12));
    Form form;
    char body[1536];
    if (write) {
        if (req->content_len >= sizeof(body)) return httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "Too large");
        if (pandacore::http::read_body_bytes(req, body, sizeof(body) - 1) != ESP_OK) return ESP_FAIL;
        if (!form.parse(body, req->content_len)) return invalid(req);
    }
    if (!settings.configured) return provision(req, path, form);
    JsonDocument doc;
    const bool auth = authorized(req);
    if (!write && path == "/api/events") return subscribe(req);
    if (!write && path == "/api/info") {
        info(doc.to<JsonObject>());
        return reply(req, doc);
    }
    if (!write && (path == "/api/status" || path == "/api/diagnose")) {
        doc["status"] = "ok";
        doc["version_fw"] = firmwareVersion();
        const auto door = PandaHCP::state();
        describeDoor(doc["door"].to<JsonObject>(), door, door.hint);
        describeSensors(doc["sensor"].to<JsonObject>());
        if (path == "/api/diagnose") {
            info(doc["hardware"].to<JsonObject>());
            runtime::describe(doc["runtime"].to<JsonObject>());
            doc["runtime"]["logStorageMounted"] = storageMounted();
            doc["runtime"]["webuiValid"] = assetsValid;
            diagnosticSettings(doc, auth);
            PandaHCP::diagnostics(doc["hcp"].to<JsonObject>(), auth);
        }
        return reply(req, doc);
    }
    if (!write && path == "/api/hcp") {
        PandaHCP::diagnostics(doc.to<JsonObject>(), auth);
        return reply(req, doc);
    }
    if (write && path == "/api/auth") {
        if (auto pwd = form.get("pwd")) {
            char hash[65];
            if (!hashPassword(pwd, hash) || !matches(hash))
                return json(req, R"({"error":"invalid auth"})", "401 Unauthorized");
            if (const char *mode = form.get("session")) {
                if (strcmp(mode, "1") && strcmp(mode, "temporary")) return invalid(req);
                const bool temporary = !strcmp(mode, "temporary");
                // Re-check the password for every backup, even with a valid session.
                char current[65];
                if (temporary && httpd_req_get_hdr_value_str(req, "Authorization", current, sizeof(current)) == ESP_OK &&
                    string_view(current).starts_with("Bearer ") && sessions.valid(string_view(current).substr(7))) {
                    doc["token"] = std::string(current);
                    return reply(req, doc);
                }
                const uint32_t lifetime = temporary ? 60 : sessionSeconds;
                pandacore::Sessions::Token token;
                if (!sessions.issue(lifetime, token))
                    return json(req, R"({"error":"session_limit"})", "429 Too Many Requests");
                doc["token"] = std::string("Bearer ") + token;
                doc["expiresIn"] = lifetime;
            } else {
                // Preserve the original token contract for existing API clients.
                doc["token"] = std::string(hash);
            }
        } else if (auth) doc["status"] = "ok";
        else return json(req, R"({"error":"invalid auth"})", "403 Forbidden");
        return reply(req, doc);
    }
    if (!auth) return json(req, R"({"error":"invalid auth"})", "403 Forbidden");
    if (!write && (path == "/api/log/debug" || path == "/api/log/access"))
        return logRequest(req, path == "/api/log/access");
    if (path.starts_with("/api/settings/")) return configure(req, path.substr(14), form);
    if (write && path == "/api/control") return control(req, form);
    if (write && path == "/api/buzzer/play" && form.get("tune"))
        return playTune(number(form.get("tune"), 3)) ? json(req, "{}") : invalid(req);
    if (write && path == "/api/restart") return restartSoon() ? saved(req, true) : maintenanceBusy(req);
    if (write && path == "/api/reset") {
        if (!claimMaintenance(true)) return maintenanceBusy(req);
        const bool ok = factoryReset();
        if (ok) sessions.clear();
        finishMaintenance(ok);
        return !ok && resetPending() ? pendingReset(req) : saved(req, ok);
    }
    if (write && path.starts_with("/api/hcp/")) {
        bool ok;
        if (path == "/api/hcp/statistics") ok = PandaHCP::requestStatistics();
        else if (path == "/api/hcp/identity") ok = PandaHCP::requestIdentity();
        else if (path == "/api/hcp/clock") ok = PandaHCP::requestClock();
        else if (path == "/api/hcp/faults") ok = PandaHCP::requestFaults();
        else return httpd_resp_send_404(req);
        return ok ? json(req, R"({"status":"queued"})", "202 Accepted") :
                    json(req, R"({"error":"hcp_busy_or_unavailable"})", "409 Conflict");
    }
    return httpd_resp_send_404(req);
}

esp_err_t route(Request req) {
    // An upload worker owns this mutex only during the atomic reservation.
    if (xSemaphoreTake(handlerLock, pdMS_TO_TICKS(50)) != pdTRUE) {
        json(req, "{}", "503 Service Unavailable");
        return ESP_FAIL;
    }
    const auto result = handleRequest(req);
    xSemaphoreGive(handlerLock);
    return result;
}
} // namespace

release::Status release::updateStatus() {
    auto status = githubUpdates.update_status();
    return {std::move(status.latest_version), status.installing};
}

bool beginUpdate(const UploadDeadline &deadline) {
    // Wait for existing file users without queuing a callback that could run
    // after timeout or notify an already-deleted worker.
    return deadline.reserve(
        [](uint32_t ms) { return xSemaphoreTake(handlerLock, pdMS_TO_TICKS(ms)) == pdTRUE; },
        [] { return claimMaintenance(); }, [] { xSemaphoreGive(handlerLock); },
        PandaHCP::preparePause, [] { finishMaintenance(false); });
}

void sendEvents(bool sensor) {
    if (eventWorker) xTaskNotify(eventWorker, sensor ? sensorEvent : doorEvent, eSetBits);
}

bool serverReady() {
    static std::atomic<bool> ready{false};
    static bool queued = false;
    if (!queued) queued = httpd_queue_work(server, [](void *) { ready = true; }, nullptr) == ESP_OK;
    return ready && assetsValid;
}

void startServer() {
    assetsValid = webui::complete(esp_rom_crc32_le);
    if (!assetsValid) ESP_LOGE("http", "Embedded WebUI integrity check failed");
    incoming = xQueueCreate(maxStreams, sizeof(Request));
    streamSlots = xSemaphoreCreateCounting(maxStreams, maxStreams);
    handlerLock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(incoming && streamSlots && handlerLock &&
                    xTaskCreatePinnedToCore(events, "events", 5120, nullptr, 3, &eventWorker, 0) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.stack_size = 14336;
    config.core_id = 0;
    config.task_priority = 5;
    config.lru_purge_enable = true;
    config.send_wait_timeout = 2;
    config.recv_wait_timeout = 3;
    const httpd_uri_t routes[] = {
        {.uri = "/*", .method = HTTP_GET, .handler = route, .user_ctx = nullptr},
        {.uri = "/*", .method = HTTP_POST, .handler = route, .user_ctx = nullptr},
        {.uri = "/*", .method = HTTP_DELETE, .handler = route, .user_ctx = nullptr},
    };
    ESP_ERROR_CHECK(pandacore::http::start_transport(server, config, routes, std::size(routes)));
}
