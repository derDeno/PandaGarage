#pragma once

#include <PandaHCP.h>

extern AppConfig appConfig;

bool startGarage() {
    PandaHCP::Config config;
    config.tx = RS_TXD;
    config.rx = RS_RXD;
    config.enable = RS_EN;
    config.gateway = appConfig.hcpBus.gateway;
    config.expert = appConfig.hcpBus.expert;
    config.address = appConfig.hcpBus.address;
    config.pauseEnabled = appConfig.hcpPause;
    config.cacheNamespace = "deviceSettings";
    config.updating = [] { return updateInProgress.load(); };
    config.log = [](const char *message, bool warning) {
        logger(message, "HCP", warning ? LOG_WARNING : LOG_INFO);
    };
    return PandaHCP::begin(config);
}

void plannedRestart(bool afterUpdate = false) {
    if (!afterUpdate && updateInProgress) return;
    PandaHCP::preparePause();
    PandaHCP::stopForRestart();
    ESP.restart();
}
