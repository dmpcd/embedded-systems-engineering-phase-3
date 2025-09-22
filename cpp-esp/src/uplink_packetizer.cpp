#include "../include/ticker_fallback.hpp"
#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>
#include "../include/uplink_packetizer.hpp"
#include "../include/logger.hpp"
#include <string.h>
#include <cmath>
#include <stdlib.h>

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
    if (!sampleBuf) return;
    int sampleCount = storage_->readLastSamples((int)toRead, sampleBuf, toRead);

    if (sampleCount == 0) {
        free(sampleBuf);
        return;
    }

    // --- Benchmarking ---
    size_t originalSize = sampleCount * sizeof(Sample);
    uint32_t startTime = micros();

    // 2. Compress the binary data
    char compressed[4096]; size_t compLen = 0;
    compressData(sampleBuf, sampleCount, compressed, sizeof(compressed), compLen);
    if (compLen == 0) {
        Logger::warn("UplinkPacketizer: compression produced empty output, skipping upload");
        free(sampleBuf);
        return;
    }
    uint32_t midTime = micros();

    // Local decompression verification (full reconstruction and value compare)
    auto verify_decompress = [&](const char* inBuf, size_t inLen, const Sample* orig, int expectedSamples) -> bool {
        if (inLen < 10) return false;
        const uint8_t* p = (const uint8_t*)inBuf;
        const uint8_t* end = p + inLen;
        uint32_t base_ts = *(const uint32_t*)p; p += 4;
        uint8_t base_reg = *p; p += 1;
        float base_val = *(const float*)p; p += 4;
        int idx = 0;
        uint32_t prev_ts = base_ts;
        float prev_val = base_val;
        // compare first sample
        if (idx >= expectedSamples) return false;
        if (orig[idx].timestamp != prev_ts || orig[idx].reg_addr != base_reg || fabs(orig[idx].value - prev_val) > 0.001f) return false;
        idx++;
        // deltas: uint16_t delta_t (seconds), int32_t delta_v (scaled by 100)
        while (p + sizeof(uint16_t) + sizeof(int32_t) <= end && idx < expectedSamples) {
            uint16_t delta_t = *(const uint16_t*)p; p += sizeof(uint16_t);
            int32_t delta_v = *(const int32_t*)p; p += sizeof(int32_t);
            prev_ts = prev_ts + (uint32_t)delta_t * 1000;
            prev_val = prev_val + ((float)delta_v / 100.0f);
            if (orig[idx].timestamp != prev_ts || orig[idx].reg_addr != base_reg || fabs(orig[idx].value - prev_val) > 0.001f) return false;
            idx++;
        }
        return idx == expectedSamples;
    };

    bool verified = verify_decompress(compressed, compLen, sampleBuf, sampleCount);
    uint32_t endTime = micros();

    Logger::info("--- Compression Benchmark ---");
    Logger::info("Original Size: %u bytes", originalSize);
    Logger::info("Compressed Size: %u bytes", compLen);
    if (compLen > 0) {
        Logger::info("Compression Ratio: %.2f:1", (float)originalSize / compLen);
    }
    Logger::info("CPU Time compress: %lu us", (unsigned long)(midTime - startTime));
    Logger::info("CPU Time verify: %lu us", (unsigned long)(endTime - midTime));
    Logger::info("Lossless verification: %s", verified ? "PASS" : "FAIL");

    // 3. Use stubs for encryption and MAC as per Milestone 3
    char encrypted[2048]; size_t encLen = 0;
    encryptData(compressed, compLen, encrypted, sizeof(encrypted), encLen);

    char mac[64]; size_t macLen = 0;
    computeMAC(encrypted, encLen, mac, sizeof(mac), macLen);

    // 4. Stage the finalized payload to disk (outbox) before attempting upload
    const int MAX_OUTBOX = 16;
    bool staged = false;
    for (int i = 0; i < MAX_OUTBOX; ++i) {
        char fname[32];
        snprintf(fname, sizeof(fname), "/outbox_%d", i);
        if (LittleFS.exists(fname)) continue; // occupied
    File f = LittleFS.open(fname, "w");
        if (!f) continue;
        f.write((const uint8_t*)encrypted, encLen);
        f.close();
        staged = true;
        break;
    }
    if (!staged) {
        Logger::warn("UplinkPacketizer: outbox full, cannot stage payload; will retry next interval");
        free(sampleBuf);
        return;
    }

    // Attempt to drain outbox (upload staged files)
    if (!drainOutbox()) {
        Logger::warn("UplinkPacketizer: Upload failed while draining outbox; staged payload retained");
    }

    free(sampleBuf);
}

void UplinkPacketizer::compressData(const Sample* samples, size_t sampleCount, char* outBuf, size_t outBufSize, size_t& outLen) {
    // Efficient binary delta compression.
    // Format: [timestamp_base (4b)][reg_addr (1b)][value_base (4b)][delta_t (2b), delta_v (4b)]...
    if (sampleCount == 0) {
        outLen = 0;
        return;
    }

    size_t outIdx = 0;
    auto write = [&](const void* data, size_t len) -> bool {
        if (outIdx + len > outBufSize) {
            return false; // Not enough space
        }
        memcpy(outBuf + outIdx, data, len);
        outIdx += len;
        return true;
    };

    // Write the base sample
    if (!write(&samples[0].timestamp, sizeof(uint32_t)) ||
        !write(&samples[0].reg_addr, sizeof(uint8_t)) ||
        !write(&samples[0].value, sizeof(float))) {
        outLen = 0;
        return;
    }

    uint32_t prev_ts = samples[0].timestamp;
    float prev = samples[0].value;
    for (size_t i = 1; i < sampleCount; i++) {
        uint16_t delta_t = (uint16_t)((samples[i].timestamp - prev_ts) / 1000); // Delta time in seconds (uint16)
        int32_t delta_v = (int32_t)((samples[i].value - prev) * 100); // Delta value scaled by 100 (int32)
        if (!write(&delta_t, sizeof(uint16_t)) || !write(&delta_v, sizeof(int32_t))) {
            outLen = 0; // Mark as failed if any part of the delta write fails
            return;
        }
        prev_ts = samples[i].timestamp;
        prev = samples[i].value;
    }
    outLen = outIdx;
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
                delay(200);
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
