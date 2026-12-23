#include "rona/domain/resolume_osc.h"

#include <cstring>

namespace rona::core {
namespace {

void appendOscString(std::vector<uint8_t>& out, const std::string& text) {
    for (char c : text) out.push_back(static_cast<uint8_t>(c));
    out.push_back(0);
    while ((out.size() & 3u) != 0u) out.push_back(0);
}

void appendUint32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
}

std::vector<uint8_t> beginMessage(const std::string& address, const char* typeTag) {
    std::vector<uint8_t> out;
    out.reserve(address.size() + 12);
    appendOscString(out, address);
    appendOscString(out, typeTag);
    return out;
}

} // namespace

std::vector<uint8_t> encodeOscFloat(const std::string& address, float value) {
    std::vector<uint8_t> out = beginMessage(address, ",f");
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    appendUint32(out, bits);
    return out;
}

std::vector<uint8_t> encodeOscInt(const std::string& address, int32_t value) {
    std::vector<uint8_t> out = beginMessage(address, ",i");
    appendUint32(out, static_cast<uint32_t>(value));
    return out;
}

std::vector<uint8_t> encodeOscString(const std::string& address, const std::string& value) {
    std::vector<uint8_t> out = beginMessage(address, ",s");
    appendOscString(out, value);
    return out;
}

} // namespace rona::core
