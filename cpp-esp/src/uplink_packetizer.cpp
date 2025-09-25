#ifndef portTICK_PERIOD_MS
#define portTICK_PERIOD_MS (1000 / configTICK_RATE_HZ)
#endif
#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>
#include "../include/ticker_fallback.hpp"
#include "../include/uplink_packetizer.hpp"
#include "../include/logger.hpp"
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

UplinkPacketizer* UplinkPacketizer::instance_ = nullptr;

UplinkPacketizer::UplinkPacketizer(DataStorage* storage, EcoHttpClient* http)
    : uploadTicker_(uploadTaskWrapper, 60000), storage_(storage), http_(http) {
    instance_ = this;
}
UplinkPacketizer::~UplinkPacketizer() { end(); }

void UplinkPacketizer::begin(uint32_t interval_ms) {
    uploadInterval_ = interval_ms;
    uploadTicker_.interval(uploadInterval_);
    running_ = true;
    uploadTicker_.start();
}

void UplinkPacketizer::end() {
    uploadTicker_.stop();
    running_ = false;
}

void UplinkPacketizer::setCloudEndpoint(const std::string& url) {
    cloudUrl_ = url;
}

void UplinkPacketizer::loop() {
    if (running_) {
        uploadTicker_.update();
    }
}


void UplinkPacketizer::uploadTask() {
    if (!storage_ || !http_ || cloudUrl_.empty()) return;
    // First, try to drain any staged payloads from disk (outbox)
    auto drainOutbox = [&]() -> bool {
        // Numeric scan of outbox files: /outbox_0, /outbox_1 ... up to MAX_OUTBOX
        const int MAX_OUTBOX = 16;
        for (int i = 0; i < MAX_OUTBOX; ++i) {
            char fname[32];
            snprintf(fname, sizeof(fname), "/outbox_%d", i);
            if (!LittleFS.exists(fname)) continue;
            File f = LittleFS.open(fname, "r");
            if (!f) continue;
            size_t len = f.size();
            if (len == 0) { f.close(); LittleFS.remove(fname); continue; }
            char* buf = (char*)malloc(len);
            if (!buf) { f.close(); return false; }
            f.readBytes(buf, len);
            f.close();
            bool ok = chunkAndUpload(buf, len);
            free(buf);
            if (ok) {
                LittleFS.remove(fname);
            } else {
                // abort drain on failure to avoid repeated immediate retries
                return false;
            }
        }
        return true;
    };

    // Attempt to drain pending uploads before creating a new block
    if (!drainOutbox()) {
        Logger::warn("UplinkPacketizer: drainOutbox aborted due to upload failure; will retry next interval");
        return;
    }
    // 1. Read last N samples from storage directly into Sample structs
    size_t cap = storage_->getBufferCapacity();
    if (cap == 0) return;
    // Limit to a reasonable maximum to avoid large stack allocations
    const size_t MAX_SAFE = 1024;
    size_t toRead = cap > MAX_SAFE ? MAX_SAFE : cap;
    Sample* sampleBuf = (Sample*)malloc(sizeof(Sample) * toRead);
    if (!sampleBuf) {
        Logger::warn("UplinkPacketizer: failed to allocate sampleBuf");
        return;
    }
    size_t sampleCount = storage_->readLastSamples((int)toRead, sampleBuf, toRead);
    if (sampleCount == 0) {
        free(sampleBuf);
        return;
    }

    // Compress samples
    size_t outBufSize = sampleCount * 8 + 16; // Estimate max compressed size
    char* compressed = (char*)malloc(outBufSize);
    if (!compressed) {
        Logger::warn("UplinkPacketizer: failed to allocate compressed buffer");
        free(sampleBuf);
        return;
    }
    size_t compLen = 0;
    // Delta encoding
    size_t outIdx = 0;
    auto write = [&](const void* data, size_t len) -> bool {
        if (outIdx + len > outBufSize) {
            return false;
        }
        memcpy(compressed + outIdx, data, len);
        outIdx += len;
        return true;
    };
    // Write base sample
    if (!write(&sampleBuf[0].timestamp, sizeof(uint32_t)) ||
        !write(&sampleBuf[0].reg_addr, sizeof(uint8_t)) ||
        !write(&sampleBuf[0].value, sizeof(float))) {
        free(sampleBuf);
        free(compressed);
        return;
    }
    for (size_t i = 1; i < sampleCount; ++i) {
        uint16_t delta_t = (uint16_t)((sampleBuf[i].timestamp - sampleBuf[i-1].timestamp) / 1000);
        int32_t delta_v = (int32_t)((sampleBuf[i].value - sampleBuf[i-1].value) * 100.0f);
        if (!write(&delta_t, sizeof(uint16_t)) || !write(&delta_v, sizeof(int32_t))) {
            free(sampleBuf);
            free(compressed);
            return;
        }
    }
    compLen = outIdx;

    // Encrypt
    char* encrypted = (char*)malloc(2048);
    if (!encrypted) {
        Logger::warn("UplinkPacketizer: failed to allocate encrypted buffer");
        free(sampleBuf);
        free(compressed);
        return;
    }
    size_t encLen = 0;
    encryptData(compressed, compLen, encrypted, 2048, encLen);

    // MAC
    char* mac = (char*)malloc(64);
    if (!mac) {
        Logger::warn("UplinkPacketizer: failed to allocate mac buffer");
        free(sampleBuf);
        free(compressed);
        free(encrypted);
        return;
    }
    size_t macLen = 0;
    computeMAC(encrypted, encLen, mac, 64, macLen);

    // Stage payload to outbox
    const int MAX_OUTBOX = 16;
        for (int i = 0; i < MAX_OUTBOX; ++i) {
            char fname[32];
            snprintf(fname, sizeof(fname), "/outbox_%d", i);
            if (LittleFS.exists(fname)) continue;
            File f = LittleFS.open(fname, "w");
            if (!f) continue;
            f.write((const uint8_t*)encrypted, encLen);
            f.close();
            break;
        }
    free(sampleBuf);
    free(compressed);
    free(encrypted);
    free(mac);
}

void UplinkPacketizer::encryptData(const char* inBuf, size_t inLen, char* outBuf, size_t outBufSize, size_t& outLen) {
    // Milestone 3 Stub: Just copy the data.
    if (outBufSize >= inLen) {
        memcpy(outBuf, inBuf, inLen);
        outLen = inLen;
    } else {
        outLen = 0;
    }
}

void UplinkPacketizer::computeMAC(const char* inBuf, size_t inLen, char* outBuf, size_t outBufSize, size_t& outLen) {
    // Milestone 3 Stub: Do nothing.
    outLen = 0;
}

bool UplinkPacketizer::chunkAndUpload(const char* data, size_t len) {
    if (!http_ || cloudUrl_.empty()) return false;
    const size_t chunkSize = 1024;
    size_t offset = 0;
    int maxRetries = 3;
    while (offset < len) {
        size_t thisChunk = (len - offset) > chunkSize ? chunkSize : (len - offset);
        int attempt = 0;
        bool success = false;
        while (attempt < maxRetries && !success) {
            EcoHttpResponse resp = http_->post(cloudUrl_.c_str(), data + offset, thisChunk, "application/octet-stream");
            success = resp.isSuccess();
            attempt++;
            if (!success && attempt < maxRetries && resp.status_code == 0) {
                // Connection level failure; short delay before retry
                vTaskDelay(200 / portTICK_RATE_MS);
            }
        }
        if (!success) {
            Logger::warn("UplinkPacketizer: failed to upload chunk at offset %u after %d attempts", (unsigned)offset, maxRetries);
            return false; // abort whole upload, don't drop remaining data
        }
        offset += thisChunk;
    }
    return true;
}

void UplinkPacketizer::uploadTaskWrapper() {
    if (instance_) {
        instance_->uploadTask();
    }
}
