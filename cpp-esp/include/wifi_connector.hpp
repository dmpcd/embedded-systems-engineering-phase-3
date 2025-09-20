#pragma once
#include <string>

class WiFiConnector {
public:
    WiFiConnector();
    ~WiFiConnector();

    // Start connection using provided credentials. If ssid is empty, no-op.
    void begin(const std::string& ssid, const std::string& password);
    // Non-blocking loop; will attempt reconnects periodically
    void loop();
    bool isConnected() const;

private:
    std::string ssid_;
    std::string password_;
    unsigned long lastAttemptMs_ = 0;
    uint32_t reconnectIntervalMs_ = 10000; // try every 10s
};
