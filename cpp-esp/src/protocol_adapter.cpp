

#include "../include/protocol_adapter.hpp"
#include "../include/modbus_frame.hpp"
#include "../include/config_manager.hpp"
#include "../include/http_client.hpp"
#include "../include/logger.hpp"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ArduinoJson.h>

// Helper to convert a hex string to a byte array.
static int hexToBytes(const char* hexStr, uint8_t* outBytes, int maxLen) {
    int len = strlen(hexStr);
    if (len % 2 != 0) return -1; // Invalid hex string length
    int byteCount = 0;
    char byte_str[3] = {0};
    for (int i = 0; i < len && byteCount < maxLen; i += 2) {
        byte_str[0] = hexStr[i];
        byte_str[1] = hexStr[i+1];
        outBytes[byteCount++] = (uint8_t)strtol(byte_str, NULL, 16);
    }
    return byteCount;
}

ProtocolAdapter::ProtocolAdapter(ConfigManager* config, HttpClient* http_client)
    : config_(config), http_client_(http_client) {}

bool ProtocolAdapter::readRegisters(uint16_t start_address, uint16_t num_registers, uint16_t *values) {
    // Create Modbus frame for read
    uint8_t frame[8];
    frame[0] = config_->getModbusConfig().slave_address;
    frame[1] = 0x03; // Function code: Read Holding Registers
    frame[2] = (start_address >> 8) & 0xFF; // Start Address Hi
    frame[3] = start_address & 0xFF;        // Start Address Lo
    frame[4] = (num_registers >> 8) & 0xFF; // Quantity Hi
    frame[5] = num_registers & 0xFF;        // Quantity Lo
    uint16_t crc = modbus_crc16(frame, 6);
    frame[6] = crc & 0xFF;
    frame[7] = (crc >> 8) & 0xFF;
    ApiConfig api = config_->getApiConfig();
    
    char hex_frame_str[17]; // 8 bytes * 2 chars/byte + 1 null terminator
    for (int i = 0; i < 8; ++i) sprintf(hex_frame_str + i*2, "%02X", frame[i]);

    char json_payload[64];
    snprintf(json_payload, sizeof(json_payload), "{\"frame\": \"%s\"}", hex_frame_str);

    ModbusConfig mb_cfg = config_->getModbusConfig();
    int maxRetries = mb_cfg.max_retries ? mb_cfg.max_retries : 3;
    int attempt = 0;
    HttpResponse resp;
    bool success = false;
    while (attempt < maxRetries && !success) {
        resp = http_client_->post(api.read_endpoint.c_str(), json_payload, strlen(json_payload), nullptr);
        success = resp.isSuccess();
        attempt++;
        if (!success && mb_cfg.retry_delay_ms) delay(mb_cfg.retry_delay_ms);
    }
    if (!success) {
        Logger::warn("ProtocolAdapter: HTTP request failed for readRegisters after %d retries.", maxRetries);
        return false;
    }

    // Parse the JSON response: {"frame": "1103040904002A2870"}
    DynamicJsonDocument doc(256);
    DeserializationError derr = deserializeJson(doc, resp.body);
    if (derr) {
        Logger::warn("ProtocolAdapter: JSON parse error in readRegisters: %s", derr.c_str());
        return false;
    }
    const char* response_frame_hex = doc["frame"];
    if (!response_frame_hex) {
        Logger::warn("ProtocolAdapter: No 'frame' in JSON response.");
        return false;
    }

    // --- Full Modbus response frame validation ---
    uint8_t response_bytes[256];
    int response_len = hexToBytes(response_frame_hex, response_bytes, sizeof(response_bytes));

    if (response_len < 5) {
        Logger::warn("ProtocolAdapter: Response frame too short (%d bytes).", response_len);
        return false; // Must have at least slave addr, func, byte count, and 2-byte CRC
    }

    // 1. Validate CRC
    uint16_t received_crc = (response_bytes[response_len - 1] << 8) | response_bytes[response_len - 2];
    uint16_t calculated_crc = modbus_crc16(response_bytes, response_len - 2);
    if (received_crc != calculated_crc) {
        Logger::warn("ProtocolAdapter: CRC mismatch. Got 0x%04X, expected 0x%04X.", received_crc, calculated_crc);
        return false;
    }

    // 2. Validate Slave Address and Function Code
    if (response_bytes[0] != config_->getModbusConfig().slave_address) {
        Logger::warn("ProtocolAdapter: Slave address mismatch. Got %d, expected %d.", response_bytes[0], config_->getModbusConfig().slave_address);
        return false;
    }
    if (response_bytes[1] == (0x03 | 0x80)) { // Check for exception response
        Logger::warn("ProtocolAdapter: Inverter returned exception code 0x%02X.", response_bytes[2]);
        return false;
    }
    if (response_bytes[1] != 0x03) {
        Logger::warn("ProtocolAdapter: Function code mismatch. Got 0x%02X, expected 0x03.", response_bytes[1]);
        return false;
    }

    // 3. Validate Byte Count
    uint8_t byte_count = response_bytes[2];
    if (byte_count != num_registers * 2) {
        Logger::warn("ProtocolAdapter: Byte count mismatch. Got %d, expected %d.", byte_count, num_registers * 2);
        return false;
    }
    // --- Validation complete ---

    // Extract register values from the validated byte array
    for (int i = 0; i < num_registers; ++i) {
        int offset = 3 + (i * 2); // Data starts at byte 3
        values[i] = (response_bytes[offset] << 8) | response_bytes[offset + 1];
    }
    return true;
}

bool ProtocolAdapter::writeRegister(uint16_t register_address, uint16_t value) {
    // Create Modbus frame for write
    uint8_t frame[8];
    frame[0] = config_->getModbusConfig().slave_address;
    frame[1] = 0x06; // Function code: Write Single Register
    frame[2] = (register_address >> 8) & 0xFF; // Register Address Hi
    frame[3] = register_address & 0xFF;        // Register Address Lo
    frame[4] = (value >> 8) & 0xFF;            // Value Hi
    frame[5] = value & 0xFF;                   // Value Lo
    uint16_t crc = modbus_crc16(frame, 6);
    frame[6] = crc & 0xFF;
    frame[7] = (crc >> 8) & 0xFF;
    ApiConfig api = config_->getApiConfig();

    char hex_frame_str[17];
    for (int i = 0; i < 8; ++i) sprintf(hex_frame_str + i*2, "%02X", frame[i]);

    char json_payload[64];
    snprintf(json_payload, sizeof(json_payload), "{\"frame\": \"%s\"}", hex_frame_str);

    ModbusConfig mb_cfg = config_->getModbusConfig();
    int maxRetries = mb_cfg.max_retries ? mb_cfg.max_retries : 3;
    int attempt = 0;
    HttpResponse resp;
    bool success = false;
    while (attempt < maxRetries && !success) {
        resp = http_client_->post(api.write_endpoint.c_str(), json_payload, strlen(json_payload), nullptr);
        success = resp.isSuccess();
        attempt++;
        if (!success && mb_cfg.retry_delay_ms) delay(mb_cfg.retry_delay_ms);
    }
    if (!success) {
        Logger::warn("ProtocolAdapter: HTTP request failed for writeRegister after %d retries.", maxRetries);
        return false;
    }

    // For a write, the response should be an echo of the request.
    DynamicJsonDocument doc(256);
    DeserializationError derr2 = deserializeJson(doc, resp.body);
    if (derr2) {
        Logger::warn("ProtocolAdapter: JSON parse error in writeRegister: %s", derr2.c_str());
        return false;
    }
    const char* response_frame_hex = doc["frame"];
    if (!response_frame_hex) {
        Logger::warn("ProtocolAdapter: No 'frame' in JSON response for write operation.");
        return false;
    }

    // A successful write is an echo. However, we should also check for an exception frame.
    if (strcmp(hex_frame_str, response_frame_hex) == 0) {
        return true; // Success
    }

    // Check if the response is a Modbus exception frame
    if (strlen(response_frame_hex) >= 4 && response_frame_hex[2] == '8' && response_frame_hex[3] == '6') { // Func code 0x06 becomes 0x86
        Logger::warn("ProtocolAdapter: Inverter returned exception on write operation.");
    }

    return false;
}

bool ProtocolAdapter::testCommunication() {
    // Simple test: try to read one register
    uint16_t value = 0;
    return readRegisters(0x00, 1, &value);
}
