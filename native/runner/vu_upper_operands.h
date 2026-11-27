#pragma once

#include <bit>
#include <cstdint>

namespace drakengard {

inline float normalizeVuOperand(float value) noexcept {
    auto bits = std::bit_cast<uint32_t>(value);
    const auto exponent = bits & 0x7f800000u;
    if (exponent == 0)
        bits &= 0x80000000u;
    else if (exponent == 0x7f800000u)
        bits = (bits & 0x80000000u) | 0x7f7fffffu;
    return std::bit_cast<float>(bits);
}

// An upper instruction evaluates its sources before committing its result.
// These views normalize a register only when the selected opcode reads it.
struct VuUpperLanes {
    const float* values;
    float operator[](unsigned lane) const noexcept { return normalizeVuOperand(values[lane]); }
};

struct VuUpperScalar {
    const float& value;
    operator float() const noexcept { return normalizeVuOperand(value); }
};

}
