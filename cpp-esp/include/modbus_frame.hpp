#pragma once

#include <stdint.h>

// CRC utility for Modbus
uint16_t modbus_crc16(const uint8_t *data, uint16_t length);
