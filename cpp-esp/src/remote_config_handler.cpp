#include "../include/remote_config_handler.hpp"
#include <Arduino.h>
#include <ArduinoJson.h>
#include "../include/logger.hpp"

RemoteConfigHandler* RemoteConfigHandler::instance_ = nullptr;

RemoteConfigHandler::RemoteConfigHandler(ConfigManager* config, HttpClient* http)
    : pollTicker_(pollTaskWrapper, 60000, 0, MILLIS), config_(config), http_(http) {
    instance_ = this;
}
RemoteConfigHandler::~RemoteConfigHandler() { end(); }

void RemoteConfigHandler::begin(uint32_t interval_ms) {
    pollInterval_ = interval_ms;
    pollTicker_.interval(pollInterval_);
    running_ = true;
    pollTicker_.start();
}

void RemoteConfigHandler::end() {
    pollTicker_.stop();
    running_ = false;
}

void RemoteConfigHandler::loop() {
    if (running_) {
        pollTicker_.update();
    }
}

void RemoteConfigHandler::pollTask() {
    updateConfigFromCloud();
}

void RemoteConfigHandler::onConfigUpdate(std::function<void()> callback) {
    onUpdateCallback_ = callback;
}

void RemoteConfigHandler::onCommand(std::function<void(const char*)> callback) {
    onCommandCallback_ = callback;
}

void RemoteConfigHandler::updateConfigFromCloud() {
    if (!http_ || !config_) return;
    
    HttpResponse resp = http_->get(config_->getApiConfig().config_endpoint.c_str());
    if (resp.isSuccess()) {
        DynamicJsonDocument doc(2048);
        DeserializationError error = deserializeJson(doc, resp.body);
        if (error) {
            return;
        }

        // Try to update the configuration
        if (config_->updateFromJsonObject(doc.as<JsonObjectConst>())) {
            if (onUpdateCallback_) onUpdateCallback_();
        }

        // Check for and execute any commands
        JsonArrayConst commands = doc["commands"];
        if (commands && onCommandCallback_) {
            for (JsonVariantConst cmd : commands) {
                String cmd_str;
                serializeJson(cmd, cmd_str);
                onCommandCallback_(cmd_str.c_str());
            }
        }
    }
}

void RemoteConfigHandler::pollTaskWrapper() {
    if (instance_) {
        instance_->pollTask();
    }
}
