
#include <Arduino.h>
#include <Ticker.h>
#include "../include/acquisition_scheduler.hpp"
#include "../include/protocol_adapter.hpp"
#include "../include/data_storage.hpp"
#include "../include/config_manager.hpp"
#include "../include/logger.hpp"

AcquisitionScheduler* AcquisitionScheduler::instance_ = nullptr;

AcquisitionScheduler::AcquisitionScheduler(ProtocolAdapter* adapter, DataStorage* storage, ConfigManager* config)
    : pollTicker_(pollTaskWrapper, (uint32_t)1000 * 1000), adapter_(adapter), storage_(storage), config_(config) {
    instance_ = this;
}
AcquisitionScheduler::~AcquisitionScheduler() { end(); }

void AcquisitionScheduler::begin(uint32_t interval_ms) {
    pollInterval_ = interval_ms;
    pollTicker_.interval(pollInterval_);
    running_ = true;
    pollTicker_.start();
}

void AcquisitionScheduler::end() {
    pollTicker_.stop();
    running_ = false;
}

void AcquisitionScheduler::updateConfig(const uint8_t* reg_list, size_t reg_count, uint32_t interval_ms) {
    regList_.assign(reg_list, reg_list + reg_count);
    if (pollInterval_ != interval_ms) {
        pollInterval_ = interval_ms;
        pollTicker_.interval(pollInterval_);
    }
}

void AcquisitionScheduler::loop() {
    pollTicker_.update();
}

void AcquisitionScheduler::pollTask() {
    if (!running_ || regList_.empty()) return;
    for (uint8_t reg : regList_) {
        uint16_t raw_value = 0;
        // Try per-register retries before giving up on this register only
        ModbusConfig mb = config_->getModbusConfig();
        int tries = mb.max_retries ? mb.max_retries : 3;
        int attempt = 0;
        bool ok = false;
        while (attempt < tries && !ok) {
            if (adapter_ && adapter_->readRegisters(reg, 1, &raw_value)) {
                ok = true;
                break;
            }
            attempt++;
            if (mb.retry_delay_ms) delay(mb.retry_delay_ms);
        }
        if (!ok) {
            Logger::warn("Acquisition: Failed to read register %d after %d attempts. Skipping.", reg, tries);
            continue; // store other registers even if this one failed
        }

        uint32_t ts = millis();
        RegisterConfig reg_config = config_->getRegisterConfig(reg);
        float gain = reg_config.gain;
        if (gain <= 0.0f) {
            Logger::warn("Acquisition: register %d has invalid gain %f, using 1.0", reg, gain);
            gain = 1.0f;
        }
        float final_value = (float)raw_value / gain;
        storage_->appendSample(ts, reg, final_value);
    }
}

void AcquisitionScheduler::pollTaskWrapper() {
    if (instance_) {
        instance_->pollTask();
    }
}

void AcquisitionScheduler::getStatistics(char* outBuf, size_t outBufSize) const {
    snprintf(outBuf, outBufSize, "interval=%lu, regs=%u, running=%d", (unsigned long)pollInterval_, (unsigned int)regList_.size(), running_);
}
