#pragma once

#include <ArduinoJson.h>
#include "PandaHCPTypes.h"

namespace PandaHCP {
struct Config {
    uint8_t tx = 17, rx = 18, enable = 16;
    bool gateway = false, expert = false, pauseEnabled = true;
    uint8_t address = 2;
    const char *cacheNamespace = nullptr;
    void (*log)(const char *message, bool warning) = nullptr;
    bool (*updating)() = nullptr;
    // Optional nonblocking wakeup. Read the updated snapshot on the application task.
    void (*onChange)() = nullptr;
};

// One controller per device. Call begin once and poll from the application loop.
bool begin(const Config &config);
void poll();
// Task progress is independent of driver availability and drive connectivity.
uint32_t progress();
bool driverReady();
DoorState state(bool consumeChanges = false);
HcpHint driveHint();
bool statusFresh();
const char *driveModel();
Statistics driveStatistics();
LastFault lastFault();
void diagnostics(ArduinoJson::JsonObject out, bool includePrivate = false);

bool openDoor();
bool closeDoor();
bool stopDoor();
bool toggleDoor();
bool halfPositionDoor();
bool ventilationPositionDoor();
bool setPosition(int percent);
bool turnLight(bool on);
bool toggleLight();
bool requestStatistics();
bool requestClock();
bool requestFaults();
bool requestIdentity();

// Advisory preflight only. Always reserve again before starting maintenance.
bool canPause();
// Reject maintenance during motion. On success, prepare or cancel the pause.
bool tryReservePause();
void preparePause();
// Check for independent motion since reserving, immediately before an update.
bool pauseStillIdle();
void cancelPause();
void stopForRestart();
}  // namespace PandaHCP
