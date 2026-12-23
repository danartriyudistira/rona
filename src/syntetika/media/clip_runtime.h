#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "syntetika/core/transport_clock.h"
#include "syntetika/media/media_asset.h"
#include "syntetika/media/playback_policy.h"

namespace syntetika::media {

enum class MediaLaneKind { Video = 0, Audio = 1 };

/// One AV source/lane attached to a clip transport. A clip graph can hold any number of
/// these (video source, separate audio file, multiple audio layers); the shared
/// ClipRuntime transport keeps them on the same timeline.
struct MediaLaneConfig {
    uint32_t nodeId = 0;
    MediaLaneKind kind = MediaLaneKind::Video;
    MediaAsset asset;
    AssetMetadata metadata;
    PlaybackPolicy policy;
    bool muted = false;
    double offsetSeconds = 0.0; ///< clip timeline position where this lane starts
    float volumeDb = 0.0f;      ///< audio lane clip gain
    float sampleGainDb = 0.0f;  ///< audio lane sample/voice gain
    float pan = 0.0f;           ///< audio lane pan -1..1
    float avOffsetMs = 0.0f;    ///< audio lane A/V calibration
};

struct LaneSnapshot {
    uint32_t nodeId = 0;
    MediaLaneKind kind = MediaLaneKind::Video;
    bool loaded = false;
    bool active = false;
    bool muted = false;
    double trimInSeconds = 0.0;
    double trimOutSeconds = 0.0;
    double sourceSeconds = 0.0;
    std::string path;
};

struct ClipRuntimeSnapshot {
    bool loaded = false;
    bool playing = false;
    bool ended = false;
    bool hasVideo = false;
    bool hasAudio = false;
    double positionSeconds = 0.0;
    double lengthSeconds = 0.0;
    double playbackRate = 0.0;
    double beatSeconds = 0.0;
    int laneCount = 0;
    std::vector<LaneSnapshot> lanes;
};

/// Headless clip transport + AV lanes: the media-core plan behind a converted RONA clip.
///
/// One TransportClock drives the whole clip timeline [0, length]; each lane maps that
/// timeline to its own source media window (trim In/Out + lane offset). Video and audio
/// output adapters read lane snapshots / source positions from the same clock, so two
/// different files in one cell stay in sync without owning separate clocks.
class ClipRuntime {
public:
    ClipRuntime() = default;

    void load(std::vector<MediaLaneConfig> lanes, float projectBpm = kBpmSyncReference);
    void clear();
    bool loaded() const { return loaded_; }
    int laneCount() const { return static_cast<int>(lanes_.size()); }

    bool hasVideo() const;
    bool hasAudio() const;
    double lengthSeconds() const { return length_; }

    void setProjectBpm(float bpm);
    float projectBpm() const { return projectBpm_; }
    double playbackRate() const;
    double beatSeconds() const;

    void play();
    void pause();
    void stop();
    void restart();
    void seek(double clipSeconds);
    bool advance(double wallSeconds);

    bool playing() const { return playing_; }
    bool ended() const { return clock_.ended; }
    double positionSeconds() const { return clock_.position; }

    /// Source-media seconds for a lane at the current clip position.
    double sourceSecondsFor(uint32_t nodeId) const;
    double sourceSecondsAt(uint32_t nodeId, double clipSeconds) const;
    LaneSnapshot laneSnapshot(uint32_t nodeId) const;
    ClipRuntimeSnapshot snapshot() const;

private:
    struct Lane {
        MediaLaneConfig config;
    };
    const MediaLaneConfig* primaryLane() const;
    double laneTrimIn(const MediaLaneConfig& lane) const;
    double laneTrimOut(const MediaLaneConfig& lane) const;
    double laneLength(const MediaLaneConfig& lane) const;
    bool laneActiveAt(const MediaLaneConfig& lane, double clipSeconds) const;
    double effectiveRate() const;
    void syncClockMode();

    std::vector<Lane> lanes_;
    core::TransportClock clock_;
    float projectBpm_ = kBpmSyncReference;
    double length_ = 0.0;
    bool loaded_ = false;
    bool playing_ = false;
};

} // namespace syntetika::media
