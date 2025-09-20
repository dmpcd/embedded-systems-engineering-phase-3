
#include <Ticker.h>
#include "../include/uplink_packetizer.hpp"
#include <string.h>
#include "../include/logger.hpp"

UplinkPacketizer* UplinkPacketizer::instance_ = nullptr;

UplinkPacketizer::UplinkPacketizer(DataStorage* storage, HttpClient* http)
    : uploadTicker_(uploadTaskWrapper, 60000, 0, MILLIS), storage_(storage), http_(http) {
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

void UplinkPacketizer::setCloudEndpoint(const char* url) {
    cloudUrl_ = url;
}

void UplinkPacketizer::loop() {
    if (running_) {
        uploadTicker_.update();
    }
}


void UplinkPacketizer::uploadTask() {
    if (!storage_ || !http_ || !cloudUrl_) return;
    // 1. Read last N samples from storage directly into Sample structs
    const int SAMPLES_TO_READ = 128; // Max samples to process in one upload cycle
    Sample sampleBuf[SAMPLES_TO_READ];
    int sampleCount = storage_->readLastSamples(SAMPLES_TO_READ, sampleBuf, SAMPLES_TO_READ);

    if (sampleCount == 0) return;

    // --- Benchmarking ---
    size_t originalSize = sampleCount * sizeof(Sample);
    uint32_t startTime = 0;

    // 2. Compress the binary data
    char compressed[2048]; size_t compLen = 0;
    compressData(sampleBuf, sampleCount, compressed, sizeof(compressed), compLen);

    uint32_t endTime = 0; // CPU time measurement is complex on ESP, stubbed for now.

    Logger::info("--- Compression Benchmark ---");
    Logger::info("Original Size: %u bytes", originalSize);
    Logger::info("Compressed Size: %u bytes", compLen);
    if (compLen > 0) {
        Logger::info("Compression Ratio: %.2f:1", (float)originalSize / compLen);
    }
    Logger::info("CPU Time: %lu us", endTime - startTime);

    // 3. Use stubs for encryption and MAC as per Milestone 3
    char encrypted[2048]; size_t encLen = 0;
    encryptData(compressed, compLen, encrypted, sizeof(encrypted), encLen);

    char mac[64]; size_t macLen = 0;
    computeMAC(encrypted, encLen, mac, sizeof(mac), macLen);

    // 4. Assemble final payload (just the encrypted/stubbed data) and upload
    chunkAndUpload(encrypted, encLen);
}

void UplinkPacketizer::compressData(const Sample* samples, size_t sampleCount, char* outBuf, size_t outBufSize, size_t& outLen) {
    // Efficient binary delta compression.
    // Format: [timestamp_base (4b)][reg_addr (1b)][value_base (4b)][delta_t (1b), delta_v (2b)]...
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
        uint8_t delta_t = (samples[i].timestamp - prev_ts) / 1000; // Delta time in seconds
        int16_t delta_v = (int16_t)((samples[i].value - prev) * 100); // Delta value scaled by 100
        if (!write(&delta_t, sizeof(uint8_t)) || !write(&delta_v, sizeof(int16_t))) {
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

void UplinkPacketizer::chunkAndUpload(const char* data, size_t len) {
    if (!http_ || !cloudUrl_) return;
    const size_t chunkSize = 1024;
    size_t offset = 0;
    int maxRetries = 3;
    while (offset < len) {
        size_t thisChunk = (len - offset) > chunkSize ? chunkSize : (len - offset);
        int attempt = 0;
        bool success = false;
        while (attempt < maxRetries && !success) {
            HttpResponse resp = http_->post(cloudUrl_, data + offset, thisChunk);
            success = resp.isSuccess();
            attempt++;
        }
        // Optionally log failure if !success
        offset += thisChunk;
    }
}

void UplinkPacketizer::uploadTaskWrapper() {
    if (instance_) {
        instance_->uploadTask();
    }
}
