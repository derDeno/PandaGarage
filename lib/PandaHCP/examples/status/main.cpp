#include <Arduino.h>
#include <PandaHCP.h>

void setup() {
    Serial.begin(115200);
    PandaHCP::Config config;
    if (!PandaHCP::begin(config)) Serial.println("Controller unavailable");
}

void loop() {
    PandaHCP::poll();
    if (PandaHCP::statusFresh()) {
        const auto door = PandaHCP::state(true);
        if (door.changed) Serial.printf("Position %.0f%%\n", door.currentPosition * 100);
    }
    delay(20);
}
