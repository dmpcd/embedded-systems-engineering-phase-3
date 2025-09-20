
#pragma once

enum ErrorCode {
    ERR_NONE = 0,
    ERR_MODBUS_CRC,
    ERR_MODBUS_TIMEOUT,
    ERR_HTTP,
    ERR_CONFIG,
    ERR_UNKNOWN
};

class ModbusException {
public:
    ModbusException(const char* msg, ErrorCode code = ERR_MODBUS_CRC) : message_(msg), code_(code) {}
    const char* what() const { return message_; }
    ErrorCode code() const { return code_; }
private:
    const char* message_;
    ErrorCode code_;
};

class HttpException {
public:
    HttpException(const char* msg, ErrorCode code = ERR_HTTP) : message_(msg), code_(code) {}
    const char* what() const { return message_; }
    ErrorCode code() const { return code_; }
private:
    const char* message_;
    ErrorCode code_;
};
