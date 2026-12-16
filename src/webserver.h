#include <Update.h>
#include <nvs_flash.h>
#include <base64.h>
#include <time.h>
#include "mbedtls/sha256.h"
#include "config.h"

extern AsyncEventSource events;
extern Preferences pref;
extern AppConfig appConfig;


volatile int lastReportedPct = 0;
volatile int currentPct = 0;


// Auth Middleware
bool isAuthorized(AsyncWebServerRequest* request) {
    if(!appConfig.useAuth) {
        return true;
    }

    if (!request->hasHeader("Authorization")) {
        request->send(403, "application/json", "{\"error\":\"missing auth\"}");
        return false;
    }

    String hash = request->getHeader("Authorization")->value();
    if (!verifyPasswordHash(hash)) {
        request->send(403, "application/json", "{\"error\":\"invalid auth\"}");
        return false;
    }
    return true;
}

String processorInfo(const String &var) {
    if (var == "TEMPLATE_DEVICE_NAME") {
        return appConfig.name;

    } else if (var == "TEMPLATE_WIFI_ICON") {
        if (WiFi.RSSI() > -50) {
            return String("assets/img/wifi-3.svg");
        } else if (WiFi.RSSI() > -65) {
            return String("assets/img/wifi-2.svg");
        } else if (WiFi.RSSI() > -80) {
            return String("assets/img/wifi-1.svg");
        } else {
            return String("assets/img/wifi-0.svg");
        }

    } else if (var == "TEMPLATE_WIFI_SIGNAL") {
        return String(WiFi.RSSI());

    } else if (var == "TEMPLATE_IP") {
        return WiFi.localIP().toString();

    } else if (var == "TEMPLATE_MAC") {
        return WiFi.macAddress();

    } else if (var == "TEMPLATE_UPTIME") {
        unsigned long uptimeMillis = millis();

        unsigned long seconds = uptimeMillis / 1000;
        unsigned long minutes = seconds / 60;
        unsigned long hours = minutes / 60;
        unsigned long days = hours / 24;

        seconds = seconds % 60;
        minutes = minutes % 60;
        hours = hours % 24;

        String uptime = String(days) + " days " + String(hours) + "h " + (minutes < 10 ? "0" : "") + String(minutes) + "min " + (seconds < 10 ? "0" : "") + String(seconds) + "s";
        return uptime;

    } else if (var == "TEMPLATE_LOCAL_TIME") {
        struct tm timeinfo;
        getLocalTime(&timeinfo);

        char timeStr[64];
        strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", &timeinfo);

        return String(timeStr) + " UTC";

    } else if (var == "TEMPLATE_VERSION_FW") {
        return VERSION;

    } else if (var == "TEMPLATE_VERSION_FS") {
        return F(appConfig.versionFs);

    } else if (var == "TEMPLATE_VERSION_HW") {
        return appConfig.hwRev;

    } else if (var == "TEMPLATE_DEVICE_SERIAL") {
        return appConfig.serialNumber;

    } else if (var == "TEMPLATE_RESTART_REASON") {
        return restartReasonString(esp_reset_reason());
    }

    return String();
}

String processorLogs(const String &var) {
    if (var == "LOG_ACCESS_TEMPLATE") {
        // check if logging is even active
        bool logging = appConfig.logAccess;

        if (!logging) {
            return "Access logging is disabled!";
        }

        File logFile = LittleFS.open("/log-access.txt", "r");
        String logContent = "";
        if (logFile) {
            while (logFile.available()) {
                String temp = logFile.readStringUntil('\n');

                // check if string begins with E: or W: and colorize it
                if (temp.indexOf("E: ") != -1) {
                    logContent += "<span class='text-danger'>" + temp + "</span><br>";
                } else if (temp.indexOf("W:") != -1) {
                    logContent += "<span class='text-warning'>" + temp + "</span><br>";
                } else if (temp.indexOf("MQTT:") != -1) {
                    logContent += "<span class='text-info'>" + temp + "</span><br>";
                } else {
                    logContent += temp + "<br>";
                }
            }
            logFile.close();
        } else {
            logContent = "empty";
        }
        return logContent;
    }

    // Return an empty string if the placeholder is unknown
    return String();
}

// AsyncTCP serializes upload callbacks. One request owns Update until disconnect.
static AsyncWebServerRequest *otaOwner = nullptr;
static size_t otaReceived = 0;
static bool otaComplete = false;

bool hasCredentials(AsyncWebServerRequest *request) {
    return !appConfig.useAuth || (request->hasHeader("Authorization") &&
        verifyPasswordHash(request->getHeader("Authorization")->value()));
}

void abortOta() {
    if (Update.isRunning()) Update.abort();
    otaOwner = nullptr;
    updateInProgress = false;
    hoermannEngine->cancelPause();
    events.send("error", "ota-progress", millis());
}

void uploadOta(AsyncWebServerRequest *request, size_t index, uint8_t *data,
               size_t len, bool final, bool filesystem) {
    if (index == 0 && !otaOwner) {
        // Upload chunks arrive before the HTTP completion handler.
        if (!hasCredentials(request) || !request->contentLength()) return;
        otaOwner = request;
        otaComplete = false;
        otaReceived = 0;
        currentPct = 0;
        updateInProgress = true;
        request->onDisconnect([request]() {
            if (otaOwner != request) return;
            if (otaComplete) {
                delay(200);
                plannedRestart(true);
            } else abortOta();
        });
        hoermannEngine->preparePause();
        if (!Update.begin(filesystem ? 0x200000 : UPDATE_SIZE_UNKNOWN, filesystem ? U_SPIFFS : U_FLASH)) {
            abortOta();
            return;
        }
    }
    if (request != otaOwner || otaComplete) return;
    if (index != otaReceived || (len && Update.write(data, len) != len)) {
        abortOta();
        return;
    }
    otaReceived += len;
    currentPct = otaReceived * 100 / request->contentLength();
    if (final) {
        if (!Update.end(!filesystem)) {
            abortOta();
            return;
        }
        otaComplete = true;
        currentPct = 100;
    }
    events.send(String(currentPct).c_str(), "ota-progress", millis());
}

void finishOta(AsyncWebServerRequest *request) {
    if (!isAuthorized(request)) return;
    if (otaOwner && otaOwner != request) {
        request->send(409, "text/plain", "Another update is in progress");
        return;
    }
    if (otaOwner != request || !otaComplete) {
        if (otaOwner == request) abortOta();
        request->send(500, "text/plain", "OTA update failed");
        return;
    }
    auto *response = request->beginResponse(200, "text/plain", "OTA update successful! Rebooting...");
    response->addHeader("Connection", "close");
    request->send(response);
}

void setupSettingsRoutes(AsyncWebServer &server) {
    server.on("/api/settings/device", HTTP_GET, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        AsyncResponseStream *response = request->beginResponseStream("application/json");
        JsonDocument doc;
        doc["name"] = appConfig.name;
        doc["lang"] = appConfig.lang;
        doc["tempUnit"] = appConfig.tempUnit;
        doc["sensorUpdateInterval"] = appConfig.sensorUpdateInterval;
        doc["thresholdTemp"] = appConfig.tempThreshold;
        doc["thresholdHumidity"] = appConfig.humThreshold;
        doc["thresholdPressure"] = appConfig.presThreshold;
        doc["thresholdLight"] = appConfig.luxThreshold;
        doc["externalSensorSet"] = appConfig.externalSensorSet;
        doc["externalSensor"] = appConfig.externalSensor;
        doc["combineSensors"] = appConfig.combineSensors;
        doc["buzzerSet"] = appConfig.buzzerSet;
        doc["buzzerTune"] = appConfig.buzzerTune;
        doc["buzzerOpening"] = appConfig.buzzerOpening;
        doc["buzzerClosing"] = appConfig.buzzerClosing;
        doc["hcpProfile"] = appConfig.hcpBus.gateway ? "gateway" : "legacy";
        doc["hcpAddress"] = appConfig.hcpBus.address;
        doc["hcpExpert"] = appConfig.hcpBus.expert;
        doc["hcpPause"] = appConfig.hcpPause;
        doc["logLevel"] = appConfig.logLevel;
        doc["logAccess"] = appConfig.logAccess;

        serializeJson(doc, *response);
        request->send(response);
    });

    server.on("/api/settings/device", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        const auto *profile = request->getParam("hcpProfile", true);
        const auto *address = request->getParam("hcpAddress", true);
        const auto *pause = request->getParam("hcpPause", true);
        const auto *expert = request->getParam("hcpExpert", true);
        auto bus = appConfig.hcpBus;
        if (!bus.apply(profile ? profile->value().c_str() : nullptr,
                       address ? address->value().c_str() : nullptr,
                       expert ? expert->value().c_str() : nullptr) ||
            (pause && pause->value() != "true" && pause->value() != "false")) {
            request->send(400, "application/json", "{\"error\":\"invalid_hcp_setting\"}");
            return;
        }
        pref.begin("deviceSettings");
        if ((profile || address || expert) && !pref.putUChar("hcpBus", bus.packed())) {
            pref.end();
            request->send(500, "application/json", "{\"error\":\"hcp_settings_write_failed\"}");
            return;
        }
        if (pause) pref.putBool("hcpPause", pause->value() == "true");


        if (request->hasParam("name", true)) {
            const String name = request->getParam("name", true)->value();
            pref.putString("name", name);
        }

        if (request->hasParam("lang", true)) {
            const String lang = request->getParam("lang", true)->value();
            pref.putString("lang", lang);
        }

        if (request->hasParam("tempUnit", true)) {
            const int tempUnit = request->getParam("tempUnit", true)->value().toInt();
            pref.putInt("tempUnit", tempUnit);
        }

        if (request->hasParam("sensorUpdateInterval", true)) {
            const int sensorUpdateInterval = request->getParam("sensorUpdateInterval", true)->value().toInt();
            pref.putInt("sensorInterval", sensorUpdateInterval);
        }

        if (request->hasParam("thresholdTemp", true)) {
            const float thresholdTemp = request->getParam("thresholdTemp", true)->value().toFloat();
            pref.putFloat("thresholdTemp", thresholdTemp);
        }

        if (request->hasParam("thresholdHumidity", true)) {
            const int thresholdHum = request->getParam("thresholdHumidity", true)->value().toInt();
            pref.putInt("thresholdHum", thresholdHum);
        }

        if (request->hasParam("thresholdPressure", true)) {
            const int thresholdPres = request->getParam("thresholdPressure", true)->value().toInt();
            pref.putInt("thresholdPres", thresholdPres);
        }

        if (request->hasParam("thresholdLight", true)) {
            const int thresholdLight = request->getParam("thresholdLight", true)->value().toInt();
            pref.putInt("thresholdLux", thresholdLight);
        }

        if (request->hasParam("externalSensorSet", true)) {
            const String val = request->getParam("externalSensorSet", true)->value();

            bool externalSensorSet = false;
            if (val == "true" || val == "1") {
                externalSensorSet = true;
            }

            pref.putBool("extSensorSet", externalSensorSet);
        }

        if (request->hasParam("externalSensor", true)) {
            const int externalSensor = request->getParam("externalSensor", true)->value().toInt();
            pref.putInt("extSensor", externalSensor);
        }

        if (request->hasParam("combineSensors", true)) {
            const String val = request->getParam("combineSensors", true)->value();

            bool combineSensors = false;
            if (val == "true" || val == "1") {
                combineSensors = true;
            }

            pref.putBool("combineSensors", combineSensors);
        }

        if (request->hasParam("buzzerSet", true)) {
            const String val = request->getParam("buzzerSet", true)->value();

            bool buzzerSet = false;
            if (val == "true" || val == "1") {
                buzzerSet = true;
            }

            pref.putBool("buzzerSet", buzzerSet);
        }

        if (request->hasParam("buzzerTune", true)) {
            const int buzzerTune = request->getParam("buzzerTune", true)->value().toInt();
            pref.putInt("buzzerTune", buzzerTune);
        }

        if (request->hasParam("buzzerOpening", true)) {
            const String val = request->getParam("buzzerOpening", true)->value();

            bool buzzerOpening = false;
            if (val == "true" || val == "1") {
                buzzerOpening = true;
            }

            pref.putBool("buzzerOpening", buzzerOpening);
        }

        if (request->hasParam("buzzerClosing", true)) {
            const String val = request->getParam("buzzerClosing", true)->value();

            bool buzzerClosing = false;
            if (val == "true" || val == "1") {
                buzzerClosing = true;
            }

            pref.putBool("buzzerClosing", buzzerClosing);
        }

        if (request->hasParam("logLevel", true)) {
            const uint8_t val = request->getParam("logLevel", true)->value().toInt();

            pref.putInt("logLevel", val);
        }

        if (request->hasParam("logAccess", true)) {
            const String val = request->getParam("logAccess", true)->value();

            bool logAccess = false;
            if (val == "true" || val == "1") {
                logAccess = true;
            }

            pref.putBool("logAccess", logAccess);
            #if DEBUG
            Serial.println("Access logging: " + String(logAccess));
            #endif

            // if loggging is set to false delete the existing file
            if (!logAccess) {
                deleteLogFile("/log-access.txt");
            }
        }

        pref.end();

        request->send(200, "application/json", "{\"status\":\"saved\"}");
        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });

    server.on("/api/settings/ha", HTTP_GET, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        AsyncResponseStream *response = request->beginResponseStream("application/json");
        JsonDocument doc;
        doc["activate"] = appConfig.haSet;
        doc["ip"] = appConfig.haIp;
        doc["port"] = appConfig.haPort;
        doc["user"] = appConfig.haUser;
        doc["pwd"] = appConfig.haPwd;

        serializeJson(doc, *response);
        request->send(response);
    });

    server.on("/api/settings/ha", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        pref.begin("haSettings");

        if (request->hasParam("activate", true)) {
            const String val = request->getParam("activate", true)->value();

            bool activate = false;
            if (val == "true" || val == "1") {
                activate = true;
            }
            pref.putBool("activate", activate);
        }

        if (request->hasParam("ip", true)) {
            const String haIp = request->getParam("ip", true)->value();
            pref.putString("ip", haIp);
        }

        if (request->hasParam("port", true)) {
            const int port = request->getParam("port", true)->value().toInt();
            pref.putInt("port", port);
        }

        if (request->hasParam("user", true)) {
            const String user = request->getParam("user", true)->value();
            pref.putString("user", user);
        }

        if (request->hasParam("pwd", true)) {
            const String pwd = request->getParam("pwd", true)->value();
            pref.putString("pwd", pwd);
        }

        pref.end();

        request->send(200, "application/json", "{\"status\":\"saved\"}");
        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });

    server.on("/api/settings/security", HTTP_GET, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        AsyncResponseStream *response = request->beginResponseStream("application/json");
        JsonDocument doc;
        doc["useAuth"] = appConfig.useAuth;

        serializeJson(doc, *response);
        request->send(response);
    });

    server.on("/api/settings/security", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        pref.begin("security");

        if (request->hasParam("pwd", true)) {
            const String pwd = request->getParam("pwd", true)->value();

            // check if password is set
            if (pwd.length() > 0) {
                String output = sha256(pwd);
                pref.putString("adminPwd", output);

                logger("Admin password updated", "Device", LOG_WARNING);
            }
        }

        if (request->hasParam("useAuth", true)) {
            const String val = request->getParam("useAuth", true)->value();

            bool useAuth = false;
            if (val == "true" || val == "1") {
                useAuth = true;
            }
            pref.putBool("useAuth", useAuth);
        }

        pref.end();

        request->send(200, "application/json", "{\"status\":\"saved\"}");
        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });

    server.on("/api/settings/wifi", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        pref.begin("wifi");

        if (request->hasParam("ssid", true)) {
            const String ssid = request->getParam("ssid", true)->value();

            pref.putString("ssid", ssid);
        }

        if (request->hasParam("pwd", true)) {
            const String pwd = request->getParam("pwd", true)->value();
            pref.putString("pwd", pwd);
        }

        pref.end();

        request->send(200, "application/json", "{\"status\":\"saved\"}");
        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });

    server.on("/api/settings/ap", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        pref.begin("wifi");

        pref.clear();
        pref.end();

        request->send(200, "application/json", "{\"status\":\"saved\"}");
        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });
}

void setupFileRoutes(AsyncWebServer &server) {
    server.on("/api/ota/fw", HTTP_POST, finishOta,
        [](AsyncWebServerRequest *r, const String &, size_t i, uint8_t *data, size_t n, bool end) {
            uploadOta(r, i, data, n, end, false);
        });
    server.on("/api/ota/fs", HTTP_POST, finishOta,
        [](AsyncWebServerRequest *r, const String &, size_t i, uint8_t *data, size_t n, bool end) {
            uploadOta(r, i, data, n, end, true);
        });
}

static void sendLogFile(AsyncWebServerRequest *request, const char *path, const char *contentType) {
    File file = LittleFS.open(path, "r");
    if (!file) {
        request->send(404, "text/plain", "Log file not found!");
        return;
    }

    // The filesystem overload tries a missing .gz fallback for zero-byte logs.
    request->send(file, path, contentType, true);
}

void setupApiRoutes(AsyncWebServer &server) {

    // simple token check endpoint
    server.on("/api/auth", HTTP_POST, [](AsyncWebServerRequest *request) {

        if (request->hasParam("pwd", true)) {
            const String pwd = request->getParam("pwd", true)->value();
            String output = sha256(pwd);

            if (!verifyPasswordHash(output)) {
                request->send(401, "application/json", "{\"error\":\"invalid auth\"}");
            } else {
                request->send(200, "application/json", "{\"token\":\"" + output + "\"}");
            }
        } else {
            if (!isAuthorized(request)) return;

            String stored = appConfig.adminPwd;
            request->send(200, "application/json", "{\"token\":\"" + stored + "\"}");
        }
    });
    
    // info endpoint returns information about the board
    server.on("/api/info", HTTP_GET, [](AsyncWebServerRequest *request) {
        AsyncResponseStream *response = request->beginResponseStream("application/json");

        JsonDocument doc;
        doc["mac"] = WiFi.macAddress();
        doc["ip"] = WiFi.localIP().toString();
        doc["hostname"] = WiFi.getHostname();
        doc["rssi"] = WiFi.RSSI();
        doc["name"] = appConfig.name;
        doc["restartReason"] = restartReasonString(esp_reset_reason());
        doc["time"] = time(nullptr);
        doc["version_fw"] = VERSION;
        doc["version_fs"] = appConfig.versionFs;
        doc["version_hw"] = appConfig.hwRev;
        doc["sn"] = appConfig.serialNumber;
        doc["uptime"] = millis();
        doc["freeHeap"] = ESP.getFreeHeap();

        serializeJson(doc, *response);
        request->send(response);
    });

    server.on("/api/hcp/statistics", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;
        if (!hoermannEngine->requestStatistics()) {
            request->send(409, "application/json", "{\"error\":\"hcp_busy_or_unavailable\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"queued\"}");
    });

    server.on("/api/hcp/clock", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;
        if (!hoermannEngine->requestClock()) {
            request->send(409, "application/json", "{\"error\":\"hcp_busy_or_unavailable\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"queued\"}");
    });

    server.on("/api/hcp/faults", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;
        if (!hoermannEngine->requestFaults()) {
            request->send(409, "application/json", "{\"error\":\"hcp_busy_or_unavailable\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"queued\"}");
    });

    server.on("/api/hcp/identity", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;
        if (!hoermannEngine->requestIdentity()) {
            request->send(409, "application/json", "{\"error\":\"hcp_busy_or_unavailable\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"queued\"}");
    });

    // Lightweight polling without WiFi settings or sensor data.
    server.on("/api/hcp", HTTP_GET, [](AsyncWebServerRequest *request) {
        JsonDocument doc;
        hoermannEngine->diagnostics(doc.to<JsonObject>(), hasCredentials(request));
        auto *response = request->beginResponseStream("application/json");
        response->addHeader("Cache-Control", "no-store");
        serializeJson(doc, *response);
        request->send(response);
    });

    // diagnose endpoint for diagnose export
    server.on("/api/diagnose", HTTP_GET, [](AsyncWebServerRequest *request) {
        AsyncResponseStream *response = request->beginResponseStream("application/json");

        JsonDocument hw;
        hw["mac"] = WiFi.macAddress();
        hw["ip"] = WiFi.localIP().toString();
        hw["hostname"] = WiFi.getHostname();
        hw["rssi"] = WiFi.RSSI();
        hw["version_fw"] = VERSION;
        hw["version_fs"] = appConfig.versionFs;
        hw["version_hw"] = appConfig.hwRev;
        hw["sn"] = appConfig.serialNumber;
        hw["uptime"] = millis();
        hw["restartReason"] = restartReasonString(esp_reset_reason());
        hw["freeHeap"] = ESP.getFreeHeap();

        JsonDocument door;
        door["position_current"] = (int)(hoermannEngine->state->currentPosition * 100);
        door["position_target"] = (int)(hoermannEngine->state->targetPosition * 100);
        door["state"] = hoermannEngine->statusFresh() ? hoermannEngine->state->translatedState : String("not connected");
        door["moving"] = (hoermannEngine->state->currentPosition != hoermannEngine->state->targetPosition);
        door["light"] = hoermannEngine->state->lightOn;

        JsonDocument sensor;
        sensor["temperature"] = appConfig.temperature;
        sensor["humidity"] = appConfig.humidity;
        sensor["pressure"] = appConfig.pressure;
        sensor["lux"] = appConfig.lux;
        sensor["thresholdTemp"] = appConfig.tempThreshold;
        sensor["thresholdHumidity"] = appConfig.humThreshold;
        sensor["thresholdPressure"] = appConfig.presThreshold;
        sensor["thresholdLight"] = appConfig.luxThreshold;
        sensor["sensorUpdateInterval"] = appConfig.sensorUpdateInterval;
        sensor["tempUnit"] = appConfig.tempUnit;
        
        // if external sensor is set, add it to the response
        if (appConfig.externalSensorSet) {
            sensor["externalSensor"] = appConfig.externalSensor;
            sensor["extSensorData"] = getExtSensorData();
        } else {
            sensor["externalSensor"] = "none";
        }
        sensor["combineSensors"] = appConfig.combineSensors;

        JsonDocument settings;
        settings["name"] = appConfig.name;
        settings["lang"] = appConfig.lang;
        settings["buzzerSet"] = appConfig.buzzerSet;
        settings["buzzerTune"] = appConfig.buzzerTune;
        settings["buzzerOpening"] = appConfig.buzzerOpening;
        settings["buzzerClosing"] = appConfig.buzzerClosing;
        settings["logLevel"] = appConfig.logLevel;
        settings["logAccess"] = appConfig.logAccess;
        settings["useAuth"] = appConfig.useAuth;
        settings["setupDone"] = appConfig.setupDone;
        settings["wifiSet"] = appConfig.wifiSet;
        settings["wifiSsid"] = appConfig.wifiSsid;
        settings["wifiSsidTest"] = appConfig.wifiSsidTest;
        settings["haSet"] = appConfig.haSet;
        settings["haIp"] = appConfig.haIp;
        settings["haPort"] = appConfig.haPort;
        
        JsonDocument doc;
        doc["status"] = "ok";
        doc["hardware"] = hw;
        hoermannEngine->diagnostics(doc["hcp"].to<JsonObject>(), hasCredentials(request));
        doc["door"] = door;
        doc["sensor"] = sensor;
        doc["settings"] = settings;


        serializeJson(doc, *response);
        request->send(response);
    });

    // status returns status of garage door and sensors
    server.on("/api/status", HTTP_GET, [](AsyncWebServerRequest *request) {
        const int doorCurrentPosition = (int)(hoermannEngine->state->currentPosition * 100);
        const int doorTargetPosition = (int)(hoermannEngine->state->targetPosition * 100);
        const auto hint = hoermannEngine->driveHint();
        const bool statusFresh = hint != HcpHint::Unknown;
        const String doorState = statusFresh ? hoermannEngine->state->translatedState : String("not connected");
        const bool light = hoermannEngine->state->lightOn;
        const bool doorMoving = doorCurrentPosition != doorTargetPosition;

        AsyncResponseStream *response = request->beginResponseStream("application/json");

        JsonDocument door;
        door["position_current"] = doorCurrentPosition;
        door["position_target"] = doorTargetPosition;
        door["state"] = doorState;
        door["statusFresh"] = statusFresh;
        if (statusFresh) door["actuatorHint"] = hint == HcpHint::On;
        door["moving"] = doorMoving;
        door["light"] = light;

        JsonDocument sensor;
        sensor["temperature"] = appConfig.temperature;
        sensor["humidity"] = appConfig.humidity;
        sensor["pressure"] = appConfig.pressure;
        sensor["lux"] = appConfig.lux;
        sensor["tempUnit"] = appConfig.tempUnit;
        sensor["combineSensors"] = appConfig.combineSensors;

        // if exxternal sensor is set, add it to the response
        if (appConfig.externalSensorSet) {
            sensor["externalSensor"] = appConfig.externalSensor;
            sensor["extSensorData"] = getExtSensorData();
        } else {
            sensor["externalSensor"] = "none";
        }

        JsonDocument doc;
        doc["status"] = "ok";
        doc["version_fw"] = VERSION;
        doc["door"] = door;
        doc["sensor"] = sensor;

        serializeJson(doc, *response);
        request->send(response);
    });

    // control door
    server.on("/api/control", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        // retrieve access header
        if (!request->hasHeader("X-Access-Source")) {
            request->send(401, "application/json", "{\"status\":\"unauthorized\"}");
            return;
        }

        String accessSource = request->getHeader("X-Access-Source")->value();

        if (accessSource != "api" && accessSource != "webui") {
            request->send(401, "application/json", "{\"status\":\"unauthorized\"}");
            return;
        }

        auto rejected = [request]() {
            request->send(503, "application/json", "{\"status\":\"hcp_unavailable_or_busy\"}");
        };
        if (request->hasParam("action", true)) {
            const String action = request->getParam("action", true)->value();

            if (action == "open") {
                if (!hoermannEngine->openDoor()) return rejected();
                loggerAccess("Door opened", accessSource);
                request->send(200, "application/json", "{\"status\":\"ok\"}");

            } else if (action == "close") {
                if (!hoermannEngine->closeDoor()) return rejected();
                loggerAccess("Door closed", accessSource);
                request->send(200, "application/json", "{\"status\":\"ok\"}");

            } else if (action == "stop") {
                if (!hoermannEngine->stopDoor()) return rejected();
                loggerAccess("Door movement stopped", accessSource);
                request->send(200, "application/json", "{\"status\":\"ok\"}");

            } else if (action == "half") {
                if (!hoermannEngine->halfPositionDoor()) return rejected();
                loggerAccess("Door half opened", accessSource);
                request->send(200, "application/json", "{\"status\":\"ok\"}");

            } else if (action == "vent") {
                if (!hoermannEngine->ventilationPositionDoor()) return rejected();
                loggerAccess("Door vent opened", accessSource);
                request->send(200, "application/json", "{\"status\":\"ok\"}");

            } else if (action == "light") {
                if (request->hasParam("state", true)) {
                    const String val = request->getParam("state", true)->value();

                    bool lightOn = false;
                    String lightState = "off";
                    if (val == "on" || val == "1") {
                        lightOn = true;
                        lightState = "on";
                    }

                    if (!hoermannEngine->turnLight(lightOn)) return rejected();
                    loggerAccess("Light turned " + lightState, accessSource);
                    request->send(200, "application/json", "{\"status\":\"ok\"}");

                } else {
                    if (!hoermannEngine->toggleLight()) return rejected();
                    loggerAccess("Light toggle", accessSource);
                    request->send(200, "application/json", "{\"status\":\"ok\"}");
                }

            } else if (action == "position") {
                if (request->hasParam("position", true)) {
                    const int position = request->getParam("position", true)->value().toInt();

                    if (position >= 0 && position <= 100) {
                        if (!hoermannEngine->setPosition(position)) return rejected();
                        loggerAccess("Door moved to position " + String(position) + "%", accessSource);
                        request->send(200, "application/json", "{\"status\":\"ok\"}");

                    } else {
                        request->send(400, "application/json", "{\"status\":\"invalid\"}");
                        return;
                    }
                } else {
                    request->send(400, "application/json", "{\"status\":\"invalid\"}");
                    return;
                }

            } else {
                request->send(400, "application/json", "{\"status\":\"invalid\"}");
                return;
            }
        } else {
            request->send(400, "application/json", "{\"status\":\"invalid\"}");
            return;
        }
    });

    server.on("/api/log/debug", HTTP_GET, [](AsyncWebServerRequest *request) {
        sendLogFile(request, "/log.csv", "text/csv");
    });

    server.on("/api/log/access", HTTP_GET, [](AsyncWebServerRequest *request) {
        sendLogFile(request, "/log-access.txt", "text/plain");
    });

    server.on("/api/log/debug", HTTP_DELETE, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        deleteLogFile("/log.csv");
        logger("Debug log file deleted by user", "Device", LOG_WARNING);
        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/log/access", HTTP_DELETE, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        deleteLogFile("/log-access.txt");
        logger("Access log file deleted by user", "Device", LOG_WARNING);
        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/buzzer/play", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        if (request->hasParam("tune", true)) {
            const int tune = request->getParam("tune", true)->value().toInt();
            playTune(tune);
        }

        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });

    server.on("/api/reset", HTTP_POST, [](AsyncWebServerRequest *request) {
        if (!isAuthorized(request)) return;

        logger("Factory reset by user requested", "Device", LOG_WARNING);

        nvs_flash_erase();
        nvs_flash_init();

        request->redirect("/");

        request->onDisconnect([]() {
            delay(200);
            plannedRestart();
        });
    });

    server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest *request) {
        
        logger("Restart by user requested", "Device", LOG_WARNING);
        request->send(200, "application/json", "{\"status\":\"restarting\"}");

        request->onDisconnect([]() {
            delay(200);
            plannedRestart();
        });
    });
}

void setupSetupRoutes(AsyncWebServer &server) {
    // setup step 1 - device name
    server.on("/api/setup/1", HTTP_GET, [](AsyncWebServerRequest *request) {
        AsyncResponseStream *response = request->beginResponseStream("application/json");
        JsonDocument doc;
        doc["name"] = appConfig.name;

        serializeJson(doc, *response);
        request->send(response);
    });

    server.on("/api/setup/1", HTTP_POST, [](AsyncWebServerRequest *request) {
        pref.begin("deviceSettings");

        if (request->hasParam("name", true)) {
            const String name = request->getParam("name", true)->value();
            pref.putString("name", name);
            copyStringToBuffer(appConfig.name, name);
        }

        if (request->hasParam("lang", true)) {
            const String lang = request->getParam("lang", true)->value();
            pref.putString("lang", lang);
            copyStringToBuffer(appConfig.lang, lang);
        }

        pref.end();
        request->send(200, "application/json", "{\"status\":\"saved\"}");
    });

    // setup step 2 - network settings
    server.on("/api/setup/2", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "application/json", "{\"status\":\"scanning\"}");
    });

    server.on("/api/setup/2", HTTP_POST, [](AsyncWebServerRequest *request) {
        // get network details
        if (request->hasParam("ssid", true)) {
            String testSsid = request->getParam("ssid", true)->value();
            copyStringToBuffer(appConfig.wifiSsidTest, testSsid);
        }

        if (request->hasParam("pwd", true)) {
            String testPwd = request->getParam("pwd", true)->value();
            copyStringToBuffer(appConfig.wifiPwdTest, testPwd);
        }

        if (request->hasParam("bssid", true)) {
            String bssid = request->getParam("bssid", true)->value();
        }

        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });

    // setup step 3 - device info
    server.on("/api/setup/3", HTTP_GET, [](AsyncWebServerRequest *request) {
        AsyncResponseStream *response = request->beginResponseStream("application/json");
        JsonDocument doc;
        doc["ip"] = WiFi.localIP().toString();
        doc["ssid"] = appConfig.wifiSsid;
        doc["pwd"] = PREF_ADMIN_PASSWORD;

        serializeJson(doc, *response);
        request->send(response);
    });

    // setup step 4 - restart and finish setup
    server.on("/api/setup/4", HTTP_POST, [](AsyncWebServerRequest *request) {
        // save the setup done flag
        pref.begin("security");
        pref.putBool("setupDone", true);
        appConfig.setupDone = true;
        pref.end();

        request->send(200, "application/json", "{\"status\":\"restarting\"}");

        request->onDisconnect([]() {
            delay(100);
            plannedRestart();
        });
    });
}

// Routing here
void routing(AsyncWebServer &server) {
    setupSetupRoutes(server);

    // these routes require authentication
    setupSettingsRoutes(server);
    setupApiRoutes(server);
    setupFileRoutes(server);

    // map requests to static files
    server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html").setFilter(ON_STA_FILTER);
    server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
    server.serveStatic("/settings", LittleFS, "/settings/").setDefaultFile("index.html");

    // captive portal mapping
    server.on("/captive", HTTP_GET, [](AsyncWebServerRequest *req) {
        AsyncWebServerResponse *response = req->beginResponse(LittleFS, "/captive.html", "text/html");
        response->addHeader("Cache-Control", "no-cache");
        response->addHeader("Pragma", "no-cache");
        response->addHeader("Expires", "-1");
        req->send(response);
    });


    // not found handler
    server.onNotFound([](AsyncWebServerRequest *request) {
        
        if (WiFi.getMode() & WIFI_AP && request->client()->remoteIP() != WiFi.softAPIP()) {
            #if DEBUG
            Serial.println("Redirecting to captive portal");
            #endif
            request->redirect("/captive");
            return;
        }

        String path = request->url();
        if (!path.endsWith(".html") && path.indexOf(".") == -1) {
            path += ".html";
        }

        if (LittleFS.exists(path)) {
            // check for info and log for processing content
            if (path == "/info.html") {
                request->send(LittleFS, path, String(), false, processorInfo);
                return;
            }

            if (path == "/logs.html") {
                request->send(LittleFS, path, String(), false, processorLogs);
                return;
            }

            request->send(LittleFS, path, String(), false);
        } else {
            request->redirect("/404");
        }
    });
}
