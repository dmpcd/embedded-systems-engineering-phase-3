#pragma once
#include <stdint.h>
#include <string>

using RegisterAddress = uint8_t;
using RegisterValue = uint16_t;

struct Register {
    RegisterAddress addr;
    RegisterValue value;
    std::string name;
    std::string unit;
    float gain;
};
