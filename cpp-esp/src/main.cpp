#include <Arduino.h>
#include "../include/ecoWatt_device.hpp"
#include "../include/logger.hpp"

EcoWattDevice device;

void setup() {
    Serial.begin(115200);
    device.setup();
    Logger::info("EcoWatt Device setup complete");
}

void loop() {
    device.loop();
}
