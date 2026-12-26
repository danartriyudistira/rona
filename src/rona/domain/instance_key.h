#pragma once

#include <cstdint>

namespace rona::core {

/// Runtime playback identity for one clip instance (G3.3 foundation).
///
/// Session: derived from clipId (the low 32 bits are free for a lane/node suffix, matching
/// the existing ClipGraph voiceId `(clipId << 32) | nodeId`). Timeline (v0.3): placementId
/// sets the high bit so one clip used by multiple placements gets distinct instance keys.
using InstanceKey = uint64_t;

inline constexpr InstanceKey kPlacementInstanceBit = 1ull << 63;

inline constexpr InstanceKey sessionInstanceKey(uint64_t clipId, uint64_t laneOrNode = 0) {
    return (clipId << 32) | (laneOrNode & 0xffffffffull);
}

inline constexpr InstanceKey placementInstanceKey(uint64_t placementId) {
    return kPlacementInstanceBit | (placementId & ~kPlacementInstanceBit);
}

inline constexpr bool isPlacementInstanceKey(InstanceKey key) {
    return (key & kPlacementInstanceBit) != 0;
}

/// Convenience for LayerRuntime: Session active state uses the clip-derived key with lane 0.
inline constexpr InstanceKey sessionClipInstanceKey(uint64_t clipId) {
    return clipId == 0 ? 0 : sessionInstanceKey(clipId);
}

} // namespace rona::core
