
#include <Arduino.h>
#include <Ticker.h>
#include "../include/acquisition_scheduler.hpp"
#include "../include/protocol_adapter.hpp"
#include "../include/data_storage.hpp"
#include "../include/config_manager.hpp"
#include "../include/logger.hpp"

AcquisitionScheduler* AcquisitionScheduler::instance_ = nullptr;

AcquisitionScheduler::AcquisitionScheduler(ProtocolAdapter* adapter, DataStorage* storage, ConfigManager* config)
    : pollTicker_(pollTaskWrapper, 1000, 0, MILLIS), adapter_(adapter), storage_(storage), config_(config) {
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
        // Inefficient: reads one register at a time. A future optimization would be to read contiguous blocks.
        if (!adapter_ || !adapter_->readRegisters(reg, 1, &raw_value)) {
            // If any register read fails, abort the entire poll task for this cycle.
            Logger::warn("Acquisition: Failed to read register %d. Aborting poll cycle.", reg);
            return;
        }
        
        uint32_t ts = millis();
        RegisterConfig reg_config = config_->getRegisterConfig(reg);
        float final_value = (float)raw_value / reg_config.gain;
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
