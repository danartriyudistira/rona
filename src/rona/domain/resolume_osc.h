#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rona::core {

/// Minimal OSC 1.0 message encoders (big-endian, 4-byte padded) used by Resolume Link.
/// No external dependency: Resolume's OSC input expects address string, typetag string and
/// 32-bit big-endian arguments.
std::vector<uint8_t> encodeOscFloat(const std::string& address, float value);
std::vector<uint8_t> encodeOscInt(const std::string& address, int32_t value);
std::vector<uint8_t> encodeOscString(const std::string& address, const std::string& value);

} // namespace rona::core
