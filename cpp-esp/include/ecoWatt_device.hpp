
#pragma once
#include <stdint.h>
#include <cstddef>
class AcquisitionScheduler;
class ProtocolAdapter;
class ConfigManager;
class DataStorage;
class UplinkPacketizer;
class RemoteConfigHandler;
class HttpClient;

class EcoWattDevice {
public:
    EcoWattDevice();
    ~EcoWattDevice();

    void setup();
    void loop();

    // Device abstraction methods
    bool isOnline() const;
    float getReading(uint8_t reg_addr) const;
    bool setControl(uint8_t reg_addr, float value);
    void getStatistics(char* outBuf, size_t outBufSize) const;

    // Callback for remote config updates
    void onConfigUpdated();
    void executeCommand(const char* cmdJson);

private:
    AcquisitionScheduler* scheduler_ = nullptr;
    ProtocolAdapter* adapter_ = nullptr;
    DataStorage* storage_ = nullptr;
    UplinkPacketizer* uplink_packetizer_ = nullptr;
    ConfigManager* config_ = nullptr;
    RemoteConfigHandler* remote_config_handler_ = nullptr;
    HttpClient* http_client_ = nullptr;
    class WiFiConnector* wifi_ = nullptr;
    // Add methods for device control, status, etc.
};
