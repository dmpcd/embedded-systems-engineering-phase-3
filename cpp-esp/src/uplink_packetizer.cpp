// src/uplink_packetizer.cpp

#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>
#include <cstring>     // memcpy, memset
#include <cstddef>     // size_t
#include <cstdint>     // uint32_t, etc.
#include <string>      // std::string

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "../include/ticker_fallback.hpp"
#include "../include/uplink_packetizer.hpp"
#include "../include/logger.hpp"

// ---------- File-local helpers ----------

static std::string bufToHex(const char* buf, size_t len) {
    static const char hex_chars[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        const unsigned char b = static_cast<unsigned char>(buf[i]);
        out.push_back(hex_chars[(b >> 4) & 0x0F]);
        out.push_back(hex_chars[b & 0x0F]);
    }
    return out;
}

// If you ever need ms→ticks, prefer pdMS_TO_TICKS(ms) (already provided by FreeRTOS).
// Do NOT redefine portTICK_PERIOD_MS to avoid redefinition warnings.

// ---------- UplinkPacketizer ----------

UplinkPacketizer* UplinkPacketizer::instance_ = nullptr;

UplinkPacketizer::UplinkPacketizer(DataStorage* storage, EcoHttpClient* http)
    : uploadTicker_(uploadTaskWrapper, 60000),
      storage_(storage),
      http_(http) {
    instance_ = this;
}

UplinkPacketizer::~UplinkPacketizer() {
    end();
}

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

// Drain any staged /outbox_* files by uploading them chunked.
// Returns true on full success; false if any chunk failed (so caller can retry later).
bool UplinkPacketizer::drainOutbox_() {
    if (!http_ || cloudUrl_.empty()) return false;

    constexpr int MAX_OUTBOX = 16;
    for (int i = 0; i < MAX_OUTBOX; ++i) {
        char fname[40];
        snprintf(fname, sizeof(fname), "/outbox_%d", i);

        if (!LittleFS.exists(fname)) continue;

        File f = LittleFS.open(fname, "r");
        if (!f) continue;

        size_t len = f.size();
        if (len == 0) {
            f.close();
            LittleFS.remove(fname);
            continue;
        }

        char* buf = static_cast<char*>(malloc(len));
        if (!buf) {
            f.close();
            return false;
        }

        size_t readBytes = f.readBytes(buf, len);
        f.close();

        if (readBytes != len) {
            free(buf);
            // Corrupt/incomplete file; remove it to avoid being stuck forever.
            LittleFS.remove(fname);
            Logger::warn("UplinkPacketizer: outbox file '%s' read mismatch; removed", fname);
            continue;
        }

        bool ok = chunkAndUpload(buf, len);
        free(buf);

        if (ok) {
            LittleFS.remove(fname);
        } else {
            // Stop here; try again next interval.
            return false;
        }
    }
    return true;
}

void UplinkPacketizer::uploadTaskWrapper() {
    if (instance_) {
        instance_->uploadTask();
    }
}

void UplinkPacketizer::uploadTask() {
    // Attempt to drain pending uploads before creating a new block.
    if (!drainOutbox_()) {
        Logger::warn("UplinkPacketizer: drainOutbox aborted due to upload failure; will retry next interval");
        return;
    }

    // 1) Pull recent samples from the ring buffer
    size_t cap = storage_ ? storage_->getBufferCapacity() : 0;
    if (cap == 0) return;

    constexpr size_t MAX_SAFE = 1024; // keep allocations bounded
    size_t toRead = (cap > MAX_SAFE) ? MAX_SAFE : cap;

    Sample* sampleBuf = static_cast<Sample*>(malloc(sizeof(Sample) * toRead));
    if (!sampleBuf) {
        Logger::warn("UplinkPacketizer: failed to allocate sampleBuf");
        return;
    }

    size_t sampleCount = storage_->readLastSamples(static_cast<int>(toRead), sampleBuf, toRead);
    if (sampleCount == 0) {
        free(sampleBuf);
        return;
    }

    // 2) Compress samples: first raw, rest as deltas
    size_t outBufSize = sampleCount * 8 + 16; // rough upper bound
    Logger::debug("compressData called: sampleCount=%u, outBufSize=%u",
                  (unsigned)sampleCount, (unsigned)outBufSize);

    char* compressed = static_cast<char*>(malloc(outBufSize));
    if (!compressed) {
        Logger::warn("UplinkPacketizer: failed to allocate compressed buffer");
        free(sampleBuf);
        return;
    }

    size_t outIdx = 0;
    auto write = [&](const void* data, size_t len) -> bool {
        if (outIdx + len > outBufSize) return false;
        memcpy(compressed + outIdx, data, len);
        outIdx += len;
        return true;
    };

    // Base sample (raw)
    if (!write(&sampleBuf[0].timestamp, sizeof(uint32_t)) ||
        !write(&sampleBuf[0].reg_addr,  sizeof(uint8_t))  ||
        !write(&sampleBuf[0].value,     sizeof(float))) {
        Logger::warn("UplinkPacketizer: failed to write base sample");
        free(sampleBuf);
        free(compressed);
        return;
    }

    // Subsequent samples (deltas)
    for (size_t i = 1; i < sampleCount; ++i) {
        int32_t ts_delta = static_cast<int32_t>(sampleBuf[i].timestamp - sampleBuf[i - 1].timestamp);
        if (ts_delta < 0) {
            Logger::warn("UplinkPacketizer: timestamp not strictly increasing at sample %u", static_cast<unsigned>(i));
            ts_delta = 0;
        }
        uint16_t delta_t = static_cast<uint16_t>(ts_delta / 1000); // seconds
        float value_delta = sampleBuf[i].value - sampleBuf[i - 1].value;
        int32_t delta_v = static_cast<int32_t>(value_delta * 100.0f); // scale by 100

        if (!write(&delta_t, sizeof(uint16_t)) || !write(&delta_v, sizeof(int32_t))) {
            Logger::warn("UplinkPacketizer: failed to write delta at sample %u", static_cast<unsigned>(i));
            free(sampleBuf);
            free(compressed);
            return;
        }
    }

    size_t compLen = outIdx;

    // Debug: print compressed payload as hex
    Logger::debug("Compressed payload (%u bytes): %s",
                  static_cast<unsigned>(compLen),
                  bufToHex(compressed, compLen).c_str());

    // 3) Encrypt (stub)
    constexpr size_t ENC_MAX = 2048;
    char* encrypted = static_cast<char*>(malloc(ENC_MAX));
    if (!encrypted) {
        Logger::warn("UplinkPacketizer: failed to allocate encrypted buffer");
        free(sampleBuf);
        free(compressed);
        return;
    }
    size_t encLen = 0;
    encryptData(compressed, compLen, encrypted, ENC_MAX, encLen);

    // 4) MAC (stub)
    constexpr size_t MAC_MAX = 64;
    char* mac = static_cast<char*>(malloc(MAC_MAX));
    if (!mac) {
        Logger::warn("UplinkPacketizer: failed to allocate mac buffer");
        free(sampleBuf);
        free(compressed);
        free(encrypted);
        return;
    }
    size_t macLen = 0;
    computeMAC(encrypted, encLen, mac, MAC_MAX, macLen);

    // 5) Stage payload to /outbox_*
    constexpr int MAX_OUTBOX = 16;
    for (int i = 0; i < MAX_OUTBOX; ++i) {
        char fname[40];
        snprintf(fname, sizeof(fname), "/outbox_%d", i);
        if (LittleFS.exists(fname)) continue; // find first empty slot

        File f = LittleFS.open(fname, "w");
        if (!f) continue;

        size_t written = f.write(reinterpret_cast<const uint8_t*>(encrypted), encLen);
        f.close();

        if (written != encLen) {
            // If we couldn't fully write the payload, remove the partial file.
            LittleFS.remove(fname);
            Logger::warn("UplinkPacketizer: failed to stage payload to '%s'", fname);
        }
        break;
    }

    free(sampleBuf);
    free(compressed);
    free(encrypted);
    free(mac);
}

void UplinkPacketizer::encryptData(const char* inBuf, size_t inLen,
                                   char* outBuf, size_t outBufSize,
                                   size_t& outLen) {
    Logger::debug("encryptData called: inLen=%u, outBufSize=%u",
                  (unsigned)inLen, (unsigned)outBufSize);

    // Milestone 3 Stub: Just copy the data.
    if (outBufSize >= inLen) {
        memcpy(outBuf, inBuf, inLen);
        outLen = inLen;
    } else {
        outLen = 0;
    }
}

void UplinkPacketizer::computeMAC(const char* /*inBuf*/, size_t inLen,
                                  char* /*outBuf*/, size_t outBufSize,
                                  size_t& outLen) {
    Logger::debug("computeMAC called: inLen=%u, outBufSize=%u",
                  (unsigned)inLen, (unsigned)outBufSize);

    // Milestone 3 Stub: Do nothing.
    outLen = 0;
}

bool UplinkPacketizer::chunkAndUpload(const char* data, size_t len) {
    Logger::debug("chunkAndUpload called: len=%u", (unsigned)len);

    if (!http_ || cloudUrl_.empty()) {
        Logger::warn("chunkAndUpload: http_ or cloudUrl_ not set");
        return false;
    }

    constexpr size_t CHUNK = 1024;
    size_t offset = 0;

    while (offset < len) {
        size_t thisChunk = (len - offset > CHUNK) ? CHUNK : (len - offset);

        int attempt = 0;
        constexpr int MAX_RETRIES = 3;
        bool success = false;

        Logger::info("[Uplink] Sending chunk to backend: endpoint=%s, offset=%u, chunk_size=%u", cloudUrl_.c_str(), (unsigned)offset, (unsigned)thisChunk);

        while (attempt < MAX_RETRIES && !success) {
            EcoHttpResponse resp =
                http_->post(cloudUrl_.c_str(), data + offset, thisChunk, "application/octet-stream");
            Logger::debug("[Uplink] Attempt %d: status_code=%d, success=%d", attempt + 1, resp.status_code, resp.isSuccess());
            success = resp.isSuccess();
            ++attempt;

            if (!success && attempt < MAX_RETRIES && resp.status_code == 0) {
                Logger::warn("[Uplink] Connection failure, retrying after delay...");
                vTaskDelay(pdMS_TO_TICKS(200));
            }
        }

        if (!success) {
            Logger::warn("UplinkPacketizer: failed to upload chunk at offset %u after %d attempts",
                         static_cast<unsigned>(offset), MAX_RETRIES);
            return false; // abort whole upload; caller will retry later
        }

        Logger::info("[Uplink] Chunk upload successful: offset=%u, size=%u", (unsigned)offset, (unsigned)thisChunk);
        offset += thisChunk;
    }

    Logger::info("[Uplink] All chunks uploaded successfully, total_len=%u", (unsigned)len);
    return true;
}

void UplinkPacketizer::loop() {
    if (running_) {
        uploadTicker_.update();
    }
}
