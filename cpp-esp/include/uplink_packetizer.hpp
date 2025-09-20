
#pragma once

#include <Ticker.h>
#include "data_storage.hpp"
#include "http_client.hpp"

class UplinkPacketizer {
public:
    UplinkPacketizer(DataStorage* storage, HttpClient* http);
    ~UplinkPacketizer();

    void begin(uint32_t interval_ms = 60000);
    void end();
    void setCloudEndpoint(const char* url);
    void loop();

private:
    Ticker uploadTicker_;
    uint32_t uploadInterval_ = 60000;
    const char* cloudUrl_ = nullptr;
    bool running_ = false;
    DataStorage* storage_ = nullptr;
    HttpClient* http_ = nullptr;
    void uploadTask();
    static void uploadTaskWrapper();
    static UplinkPacketizer* instance_;
    void compressData(const Sample* samples, size_t sampleCount, char* outBuf, size_t outBufSize, size_t& outLen);
    void encryptData(const char* inBuf, size_t inLen, char* outBuf, size_t outBufSize, size_t& outLen);
    void computeMAC(const char* inBuf, size_t inLen, char* outBuf, size_t outBufSize, size_t& outLen);
    void chunkAndUpload(const char* data, size_t len);
};
