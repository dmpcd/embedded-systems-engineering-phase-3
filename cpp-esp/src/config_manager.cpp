#include "../include/config_manager.hpp"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "../include/logger.hpp"


ConfigManager::ConfigManager(const char* config_file) {
    loadConfig(config_file);
}

ConfigManager::~ConfigManager() {}

void ConfigManager::loadConfig(const char* config_file) {
    if (!LittleFS.begin()) return;
    File file = LittleFS.open(config_file, "r");
    if (!file) return;
    DynamicJsonDocument doc(4096);
    DeserializationError error = deserializeJson(doc, file);
    if (error) {
        Logger::error("Failed to parse config file: %s", error.c_str());
        file.close();
        return;
    }
    // Modbus config
    modbus_config_.slave_address = doc["modbus"]["slave_address"].as<uint8_t>();
    modbus_config_.timeout_ms = doc["modbus"]["timeout_ms"].as<uint32_t>();
    modbus_config_.max_retries = doc["modbus"]["max_retries"].as<uint8_t>();
    modbus_config_.retry_delay_ms = doc["modbus"]["retry_delay_ms"].as<uint32_t>();
    // API config
    api_config_.base_url = doc["api"]["base_url"].as<std::string>();
    api_config_.read_endpoint = doc["api"]["endpoints"]["read"].as<std::string>();
    api_config_.write_endpoint = doc["api"]["endpoints"]["write"].as<std::string>();
    api_config_.api_key = doc["api"]["api_key"].as<std::string>();
    // optional upload endpoint
    if (doc["api"]["endpoints"].containsKey("upload")) {
        api_config_.upload_endpoint = doc["api"]["endpoints"]["upload"].as<std::string>();
    }
    // config endpoint
    if (doc["api"]["endpoints"].containsKey("config")) {
        api_config_.config_endpoint = doc["api"]["endpoints"]["config"].as<std::string>();
    }
    // Registers
    JsonArray regs = doc["registers"].as<JsonArray>();
    register_configs_.clear();
    for (JsonVariant reg : regs) {
        RegisterConfig new_reg;
        new_reg.addr = reg["addr"].as<uint8_t>();
        new_reg.gain = reg["gain"].as<float>();
        new_reg.name = reg["name"].as<std::string>();
        new_reg.unit = reg["unit"].as<std::string>();
        new_reg.access = reg["access"].as<std::string>();
        register_configs_.push_back(new_reg);
    }

    // Acquisition config
    acquisition_config_.polling_interval_ms = doc["acquisition"]["polling_interval_ms"].as<uint32_t>();
    JsonArray min_regs = doc["acquisition"]["minimum_registers"].as<JsonArray>();
    acquisition_config_.minimum_registers.clear();
    for (JsonVariant v : min_regs) {
        acquisition_config_.minimum_registers.push_back(v.as<uint8_t>());
    }
    acquisition_config_.background_polling = doc["acquisition"]["background_polling"].as<bool>();
    file.close();

    // .env support: override config values from /config/.env if present
    File envFile = LittleFS.open("/config/.env", "r");
    if (envFile) {
        while (envFile.available()) {
            String line = envFile.readStringUntil('\n');
            int eqIdx = line.indexOf('=');
            if (eqIdx > 0) {
                String key = line.substring(0, eqIdx);
                String value = line.substring(eqIdx + 1);
                key.trim();
                if (key == "API_BASE_URL") api_config_.base_url = value.c_str(); // String::c_str() is safe here
                if (key == "API_KEY") api_config_.api_key = value.c_str();
                if (key == "LOG_LEVEL") logging_config_.log_level = value.c_str();
                if (key == "LOG_FILE") logging_config_.log_file = value.c_str();
                // Add more overrides as needed
            }
        }
        envFile.close();
    }
    // Logging config
    if (doc.containsKey("logging")) {
        logging_config_.log_level = doc["logging"]["log_level"].as<std::string>();
        logging_config_.log_file = doc["logging"]["log_file"].as<std::string>();
        logging_config_.flush_on_write = doc["logging"]["flush_on_write"].as<bool>();
    } else {
        logging_config_.log_level = "INFO";
        logging_config_.log_file = "/logs/main.log";
        logging_config_.flush_on_write = true;
    }
}

ModbusConfig ConfigManager::getModbusConfig() const { return modbus_config_; }
ApiConfig ConfigManager::getApiConfig() const { return api_config_; }
RegisterConfig ConfigManager::getRegisterConfig(uint8_t addr) const {
    for (const auto& config : register_configs_) {
        if (config.addr == addr) return config;
    }
    return RegisterConfig{};
}

AcquisitionConfig ConfigManager::getAcquisitionConfig() const { return acquisition_config_; }

bool ConfigManager::updateFromJsonObject(JsonObjectConst doc) {
    // Only update fields that are present in the new config
    JsonObjectConst acquisition = doc["acquisition"];
    if (acquisition) {
        acquisition_config_.polling_interval_ms = acquisition["polling_interval_ms"] | acquisition_config_.polling_interval_ms;
        JsonArrayConst min_regs = acquisition["minimum_registers"];
        if (min_regs) {
            acquisition_config_.minimum_registers.clear();
            for (JsonVariantConst v : min_regs) {
                acquisition_config_.minimum_registers.push_back(v.as<uint8_t>());
            }
        }
    }
    // Add other updatable config sections here (e.g., logging)
    return true;
}
