#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace rona::core {

/// Soft transport focus (UI state, not persisted in the project):
/// - SessionLive: Session cells/columns trigger normally (Timeline override rules apply).
/// - TimelineArmed: Timeline owns transport; Session triggers on layers need an explicit
///   override (Alt+click) and locked layers always reject them.
enum class TransportFocus { SessionLive, TimelineArmed };

/// Runtime ownership of one layer's playback.
enum class LayerOwner { SessionLive, Timeline, SessionOverride, Locked };

/// Headless arbiter for Session <-> Timeline command permission and ownership. Pure domain
/// data; the host routes every Session trigger path through it so no path can silently
/// steal a Timeline-owned layer while Timeline is armed.
class TransportArbiter {
public:
    void setFocus(TransportFocus focus) { focus_ = focus; }
    TransportFocus focus() const { return focus_; }
    bool timelineArmed() const { return focus_ == TransportFocus::TimelineArmed; }

    /// Adds/removes layer ids while preserving ownership of layers that still exist.
    void configure(const std::vector<uint64_t>& layerIds) {
        std::unordered_map<uint64_t, LayerOwner> next;
        std::unordered_map<uint64_t, bool> nextLocked;
        for (uint64_t id : layerIds) {
            if (id == 0) continue;
            const auto it = owners_.find(id);
            next[id] = it != owners_.end() ? it->second : LayerOwner::SessionLive;
            const auto lockIt = locked_.find(id);
            nextLocked[id] = lockIt != locked_.end() && lockIt->second;
        }
        owners_ = std::move(next);
        locked_ = std::move(nextLocked);
    }

    void setLocked(uint64_t layerId, bool locked) {
        if (layerId == 0) return;
        locked_[layerId] = locked;
        if (locked) owners_[layerId] = LayerOwner::Locked;
        else if (owners_[layerId] == LayerOwner::Locked)
            owners_[layerId] = LayerOwner::SessionLive;
    }

    bool isLocked(uint64_t layerId) const {
        const auto it = locked_.find(layerId);
        return it != locked_.end() && it->second;
    }

    LayerOwner owner(uint64_t layerId) const {
        const auto it = owners_.find(layerId);
        return it != owners_.end() ? it->second : LayerOwner::SessionLive;
    }

    /// True when a Session command may launch on the layer. Explicit override only takes
    /// effect while Timeline is armed and the layer is not locked.
    bool canSessionLaunch(uint64_t layerId, bool explicitOverride) const {
        if (isLocked(layerId)) return false;
        if (focus_ == TransportFocus::SessionLive) return true;
        return explicitOverride;
    }

    /// Records an accepted Session launch. Returns false when the launch is denied.
    /// A zero layer id (legacy/unassigned project) cannot be ownership-tracked, but it
    /// must not make Session triggers fail while focus allows them.
    bool noteSessionLaunch(uint64_t layerId, bool explicitOverride) {
        if (!canSessionLaunch(layerId, explicitOverride)) return false;
        if (layerId == 0) return true;
        const LayerOwner before = owner(layerId);
        if (before == LayerOwner::Timeline)
            owners_[layerId] = LayerOwner::SessionOverride;
        else if (before != LayerOwner::Locked)
            owners_[layerId] = LayerOwner::SessionLive;
        return true;
    }

    bool canLaunchColumn(bool explicitOverride) const {
        return explicitOverride || focus_ != TransportFocus::TimelineArmed;
    }

    void noteTimelineStarted(uint64_t layerId) {
        if (layerId == 0) return;
        if (isLocked(layerId)) return; // locked layer keeps its Session-Lock owner
        owners_[layerId] = LayerOwner::Timeline;
    }

    void noteTimelineStopped(uint64_t layerId) {
        if (layerId == 0) return;
        if (owners_[layerId] == LayerOwner::Timeline)
            owners_[layerId] = LayerOwner::SessionLive;
        // SessionOverride survives Timeline stop: the manual Session clip is still live
        // and remains owned by Session until it is stopped/cleared.
    }

    /// Explicit transport jump (seek/page switch): clears Session override bookkeeping;
    /// active placements will re-assert Timeline ownership as Started/Seeked events arrive.
    void noteTimelineSeek() {
        for (auto& [id, owner] : owners_)
            if (owner == LayerOwner::SessionOverride) owner = LayerOwner::SessionLive;
    }

    /// User chose "Return to Timeline" for a layer: drop override immediately.
    void returnToTimeline(uint64_t layerId) {
        if (layerId == 0) return;
        if (owners_[layerId] == LayerOwner::SessionOverride)
            owners_[layerId] = LayerOwner::SessionLive;
    }

    void resetOverrides() {
        for (auto& [id, owner] : owners_)
            if (owner == LayerOwner::SessionOverride || owner == LayerOwner::Timeline)
                owner = LayerOwner::SessionLive;
    }

    bool canEditTimeline(bool timelinePlaying) const { return !timelinePlaying; }

private:
    TransportFocus focus_ = TransportFocus::SessionLive;
    std::unordered_map<uint64_t, LayerOwner> owners_;
    std::unordered_map<uint64_t, bool> locked_;
};

} // namespace rona::core
