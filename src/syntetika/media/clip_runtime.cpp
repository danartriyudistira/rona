#include "syntetika/media/clip_runtime.h"

#include <algorithm>
#include <cmath>

namespace syntetika::media {

double ClipRuntime::laneTrimIn(const MediaLaneConfig& lane) const {
    return media::trimInSeconds(lane.policy, lane.asset.durationSeconds);
}

double ClipRuntime::laneTrimOut(const MediaLaneConfig& lane) const {
    return media::trimOutSeconds(lane.policy, lane.asset.durationSeconds);
}

double ClipRuntime::laneLength(const MediaLaneConfig& lane) const {
    return std::max(0.0, laneTrimOut(lane) - laneTrimIn(lane));
}

const MediaLaneConfig* ClipRuntime::primaryLane() const {
    for (const Lane& lane : lanes_)
        if (lane.config.kind == MediaLaneKind::Video && lane.config.asset.valid())
            return &lane.config;
    for (const Lane& lane : lanes_)
        if (lane.config.kind == MediaLaneKind::Audio && lane.config.asset.valid())
            return &lane.config;
    return nullptr;
}

void ClipRuntime::load(std::vector<MediaLaneConfig> lanes, float projectBpm) {
    lanes_.clear();
    for (MediaLaneConfig& lane : lanes) {
        if (!lane.asset.valid()) continue;
        lane.offsetSeconds = std::max(0.0, lane.offsetSeconds);
        lanes_.push_back(Lane{std::move(lane)});
    }
    projectBpm_ = std::clamp(projectBpm > 0.0f ? projectBpm : kBpmSyncReference, 1.0f, 400.0f);
    loaded_ = !lanes_.empty();
    playing_ = false;
    clock_ = core::TransportClock{};
    length_ = 0.0;
    const MediaLaneConfig* primary = primaryLane();
    if (primary) {
        length_ = std::max(0.05, laneLength(*primary));
        if (length_ <= 0.05 && primary->asset.durationSeconds > 0.0)
            length_ = primary->asset.durationSeconds;
        clock_.setRange(0.0, length_);
        clock_.seek(0.0);
        syncClockMode();
        clock_.rate = effectiveRate();
    }
}

void ClipRuntime::clear() {
    lanes_.clear();
    clock_ = core::TransportClock{};
    length_ = 0.0;
    loaded_ = false;
    playing_ = false;
}

bool ClipRuntime::hasVideo() const {
    for (const Lane& lane : lanes_)
        if (lane.config.kind == MediaLaneKind::Video && lane.config.asset.valid()) return true;
    return false;
}

bool ClipRuntime::hasAudio() const {
    for (const Lane& lane : lanes_) {
        if (lane.config.kind != MediaLaneKind::Audio || !lane.config.asset.valid()) continue;
        if (!lane.config.muted) return true;
    }
    return false;
}

double ClipRuntime::playbackRate() const {
    const MediaLaneConfig* primary = primaryLane();
    return primary ? static_cast<double>(media::playbackRate(primary->policy, projectBpm_)) : 0.0;
}

double ClipRuntime::beatSeconds() const {
    const MediaLaneConfig* primary = primaryLane();
    return primary ? media::beatSeconds(primary->policy, projectBpm_) : 0.0;
}

double ClipRuntime::effectiveRate() const {
    if (!loaded_ || !playing_) return 0.0;
    const MediaLaneConfig* primary = primaryLane();
    if (!primary) return 0.0;
    if (primary->policy.direction == 2) return 0.0;
    if (primary->policy.transport_mode == kTransportManual) return 0.0;
    return playbackRate();
}

void ClipRuntime::setProjectBpm(float bpm) {
    projectBpm_ = std::clamp(bpm > 0.0f ? bpm : kBpmSyncReference, 1.0f, 400.0f);
    clock_.rate = effectiveRate();
}

void ClipRuntime::syncClockMode() {
    const MediaLaneConfig* primary = primaryLane();
    clock_.mode = primary ? clockModeFor(primary->policy.play_mode) : core::ClockMode::Loop;
}

void ClipRuntime::play() {
    if (!loaded_) return;
    if (clock_.ended) {
        clock_.seek(0.0);
        clock_.ended = false;
    }
    playing_ = true;
    clock_.rate = effectiveRate();
}

void ClipRuntime::pause() {
    playing_ = false;
    clock_.rate = 0.0;
}

void ClipRuntime::stop() {
    playing_ = false;
    clock_.seek(0.0);
    clock_.rate = 0.0;
}

void ClipRuntime::restart() {
    clock_.seek(0.0);
    clock_.ended = false;
}

void ClipRuntime::seek(double clipSeconds) {
    if (!loaded_) return;
    clock_.seek(clipSeconds);
}

bool ClipRuntime::advance(double wallSeconds) {
    if (!loaded_ || !playing_ || !(wallSeconds > 0.0)) return false;
    const double rate = effectiveRate();
    if (rate <= 0.0) return false;
    clock_.rate = rate;
    return clock_.advance(wallSeconds);
}

bool ClipRuntime::laneActiveAt(const MediaLaneConfig& lane, double clipSeconds) const {
    if (clipSeconds < lane.offsetSeconds) return false;
    const double source = laneTrimIn(lane) + (clipSeconds - lane.offsetSeconds);
    return source <= laneTrimOut(lane) + 1e-9;
}

double ClipRuntime::sourceSecondsAt(uint32_t nodeId, double clipSeconds) const {
    for (const Lane& lane : lanes_) {
        if (lane.config.nodeId != nodeId) continue;
        const double in = laneTrimIn(lane.config);
        const double out = laneTrimOut(lane.config);
        const double local = clipSeconds - lane.config.offsetSeconds;
        if (local < 0.0) return in;
        return std::clamp(in + local, in, out);
    }
    return 0.0;
}

double ClipRuntime::sourceSecondsFor(uint32_t nodeId) const {
    return sourceSecondsAt(nodeId, clock_.position);
}

LaneSnapshot ClipRuntime::laneSnapshot(uint32_t nodeId) const {
    LaneSnapshot out;
    for (const Lane& lane : lanes_) {
        if (lane.config.nodeId != nodeId) continue;
        const MediaLaneConfig& config = lane.config;
        out.nodeId = config.nodeId;
        out.kind = config.kind;
        out.loaded = config.asset.valid();
        out.active = laneActiveAt(config, clock_.position);
        out.muted = config.muted;
        out.trimInSeconds = laneTrimIn(config);
        out.trimOutSeconds = laneTrimOut(config);
        out.sourceSeconds = sourceSecondsAt(config.nodeId, clock_.position);
        out.path = config.asset.path;
        break;
    }
    return out;
}

ClipRuntimeSnapshot ClipRuntime::snapshot() const {
    ClipRuntimeSnapshot out;
    out.loaded = loaded_;
    out.playing = playing_;
    out.ended = clock_.ended;
    out.hasVideo = hasVideo();
    out.hasAudio = hasAudio();
    out.positionSeconds = clock_.position;
    out.lengthSeconds = length_;
    out.playbackRate = playbackRate();
    out.beatSeconds = beatSeconds();
    out.laneCount = static_cast<int>(lanes_.size());
    out.lanes.reserve(lanes_.size());
    for (const Lane& lane : lanes_) out.lanes.push_back(laneSnapshot(lane.config.nodeId));
    return out;
}

} // namespace syntetika::media
