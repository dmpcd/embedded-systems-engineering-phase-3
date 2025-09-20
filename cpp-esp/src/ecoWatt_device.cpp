#include "../include/ecoWatt_device.hpp"
#include "../include/acquisition_scheduler.hpp"
#include "../include/data_storage.hpp"
#include "../include/protocol_adapter.hpp"
#include "../include/config_manager.hpp"
#include "../include/uplink_packetizer.hpp"
#include "../include/remote_config_handler.hpp"
#include "../include/http_client.hpp"
#include "../include/logger.hpp"
#include "../include/wifi_connector.hpp"
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <cstddef>
#include <cstdio>
#include <stdint.h>
#include <ArduinoJson.h>

EcoWattDevice::EcoWattDevice() {}
EcoWattDevice::~EcoWattDevice() {
    delete scheduler_;
    delete adapter_;
    delete storage_;
    delete uplink_packetizer_;
    delete remote_config_handler_;
    delete http_client_;
    delete config_;
    delete wifi_;
}

bool EcoWattDevice::isOnline() const {
    return WiFi.status() == WL_CONNECTED;
}

float EcoWattDevice::getReading(uint8_t reg_addr) const {
    if (!adapter_ || !config_) return 0.0f; // Or NAN

    uint16_t raw_value = 0;
    if (adapter_->readRegisters(reg_addr, 1, &raw_value)) {
        RegisterConfig reg_config = config_->getRegisterConfig(reg_addr);
        if (reg_config.gain > 0) {
            return (float)raw_value / reg_config.gain;
        }
        return (float)raw_value;
    }
    return 0.0f; // Or NAN
}

bool EcoWattDevice::setControl(uint8_t reg_addr, float value) {
    if (!adapter_ || !config_) return false;

    RegisterConfig reg_config = config_->getRegisterConfig(reg_addr);
    if (reg_config.access.find("Write") == std::string::npos) {
        return false; // Not a writable register
    }

    uint16_t raw_value = (uint16_t)(value * reg_config.gain);
    return adapter_->writeRegister(reg_addr, raw_value);
}

void EcoWattDevice::getStatistics(char* outBuf, size_t outBufSize) const {
    // This can be expanded to gather more detailed stats from other modules
    // For example: scheduler_->getStatistics(buf, size);
    // For now, we provide basic uptime and connectivity.
    snprintf(outBuf, outBufSize, "uptime=%lu, online=%d", millis(), isOnline());
}

void EcoWattDevice::onConfigUpdated() {
    Logger::info("Remote configuration updated. Applying changes...");
    AcquisitionConfig acq_conf = config_->getAcquisitionConfig();
    scheduler_->updateConfig(acq_conf.minimum_registers.data(), acq_conf.minimum_registers.size(), acq_conf.polling_interval_ms);
}

void EcoWattDevice::executeCommand(const char* cmdJson) {
    if (!adapter_) return;

    DynamicJsonDocument doc(256);
    DeserializationError error = deserializeJson(doc, cmdJson);
    if (error) {
        Logger::warn("Failed to parse command JSON: %s", cmdJson);
        return;
    }

    const char* command = doc["command"];
    if (command && strcmp(command, "write") == 0) {
        uint8_t reg_addr = doc["register"];
        float value = doc["value"];

        if (config_) {
            RegisterConfig reg_config = config_->getRegisterConfig(reg_addr);
            if (reg_config.gain > 0) {
                uint16_t raw_value = (uint16_t)(value * reg_config.gain);
                adapter_->writeRegister(reg_addr, raw_value);
            }
        }
    }
}

void EcoWattDevice::setup() {
    // Initialize WiFi, SPIFFS, config, etc.
    if (!config_) {
        config_ = new ConfigManager();
    }
    if (!storage_) {
        storage_ = new DataStorage();
    }

    ApiConfig api_conf = config_->getApiConfig();
    if (!http_client_) {
        ModbusConfig mbc = config_->getModbusConfig();
        http_client_ = new HttpClient(api_conf.base_url, mbc.timeout_ms);
    }

    // WiFi: use wifi config if present in config.json, otherwise rely on /config/.env overrides
    std::string ssid;
    std::string pwd;
    DynamicJsonDocument cfgDoc(512);
    // Attempt to read wifi from config manager by re-parsing file (quick and simple)
    // ConfigManager already reads /config/.env overrides, so we only need to read static config file.
    // For simplicity we ask ConfigManager for API base and use .env for credentials if needed.
    // If user provided wifi creds in JSON, read them directly from LittleFS file here.
    File f = LittleFS.open("/config/config.json", "r");
    if (f) {
        DeserializationError err = deserializeJson(cfgDoc, f);
        if (!err) {
            if (cfgDoc.containsKey("wifi")) {
                ssid = cfgDoc["wifi"]["ssid"].as<std::string>();
                pwd = cfgDoc["wifi"]["password"].as<std::string>();
            }
        }
        f.close();
    }

    if (!wifi_) wifi_ = new WiFiConnector();
    if (!ssid.empty()) {
        wifi_->begin(ssid, pwd);
    }
    
    // Set the mandatory API key for all requests
    const char* header_keys[] = {"Authorization"};
    const char* header_values[] = {api_conf.api_key.c_str()};
    http_client_->setDefaultHeaders(header_keys, header_values, 1);

    if (!adapter_) {
        adapter_ = new ProtocolAdapter(config_, http_client_);
    }


        if (!uplink_packetizer_) {
            uplink_packetizer_ = new UplinkPacketizer(storage_, http_client_);
            // prefer explicit upload endpoint; fall back to write endpoint for backwards compatibility
            if (!api_conf.upload_endpoint.empty()) {
                uplink_packetizer_->setCloudEndpoint(api_conf.upload_endpoint);
            } else {
                uplink_packetizer_->setCloudEndpoint(api_conf.write_endpoint);
            }
            uplink_packetizer_->begin(15 * 60 * 1000); // Upload every 15 minutes
        }

    if (!scheduler_) {
        scheduler_ = new AcquisitionScheduler(adapter_, storage_, config_);
        AcquisitionConfig acq_conf = config_->getAcquisitionConfig();
        scheduler_->updateConfig(acq_conf.minimum_registers.data(), acq_conf.minimum_registers.size(), acq_conf.polling_interval_ms);
        scheduler_->begin(acq_conf.polling_interval_ms);
    }

    if (!remote_config_handler_) {
        remote_config_handler_ = new RemoteConfigHandler(config_, http_client_);
        remote_config_handler_->onConfigUpdate([this]() { this->onConfigUpdated(); });
        remote_config_handler_->onCommand([this](const char* cmdJson) { this->executeCommand(cmdJson); });
        remote_config_handler_->begin(60000); // Check for new config every 60 seconds
    }

    // Perform a one-time write operation as part of Milestone 2 requirements.
    // Write a safe default to a writable register if configured.
    // If register 8 is present and writable, write zero (as a demo)
    RegisterConfig rc = config_->getRegisterConfig(8);
    if (rc.access.find("Write") != std::string::npos) {
        uint16_t raw_value = (uint16_t)(0 * rc.gain);
        bool ok = adapter_->writeRegister(8, raw_value);
        Logger::info("Demo write to reg 8 result: %d", ok);
    }
}

void EcoWattDevice::loop() {
    // Main polling, control, and data acquisition loop
    if (storage_) storage_->loop();
    if (scheduler_) scheduler_->loop();
    if (uplink_packetizer_) uplink_packetizer_->loop();
    if (remote_config_handler_) remote_config_handler_->loop();
    if (wifi_) wifi_->loop();
    // Other device logic...
}
