#pragma once

#include <cstdint>
#include <string>

#include "syntetika/core/transport_clock.h"
#include "syntetika/media/media_asset.h"
#include "syntetika/media/playback_policy.h"

namespace syntetika::media {

/// Read-only state handed to hosts/UI/tests. Hosts draw and schedule from snapshots instead
/// of reaching into the deck's mutable clock.
struct DeckSnapshot {
    bool loaded = false;
    uint64_t assetId = 0;
    std::string path;
    double durationSeconds = 0.0;
    double positionSeconds = 0.0;
    double trimInSeconds = 0.0;
    double trimOutSeconds = 0.0;
    double cueSeconds = -1.0;
    double playbackRate = 0.0;
    double beat = 0.0;
    double beatSeconds = 0.0;
    bool playing = false;
    bool ended = false;
    bool needsPreciseTrimLoop = false;
    bool usesEngineLoopVideo = false;
    PlayMode playMode = PlayMode::Loop;
    int direction = 0;
    int transportMode = kTransportTimeline;
};

/// Headless media deck: the first real runtime slice of Syntetika Media Core.
///
/// It owns the asset binding, trim/cue/loop/tempo policy and the authoritative transport
/// clock. Decode/audio/video output adapters live in the host, while RONA and a future
/// standalone player both drive this same state machine.
class MediaDeck {
public:
    MediaDeck() = default;

    void loadAsset(MediaAsset asset, AssetMetadata metadata = {});
    void unload();
    bool hasAsset() const { return loaded_; }

    const MediaAsset& asset() const { return asset_; }
    const AssetMetadata& metadata() const { return metadata_; }
    void setMetadata(AssetMetadata metadata);

    PlaybackPolicy& policy() { return policy_; }
    const PlaybackPolicy& policy() const { return policy_; }

    // --- Edit commands -----------------------------------------------------
    void setTrim(double inSeconds, double outSeconds);
    void setCueSeconds(double seconds);
    void setPlayMode(PlayMode mode);
    void setDirection(int direction);
    void setTransportMode(int mode);
    void setSpeed(float speed);
    void setBpmMultiplier(float multiplier);
    void setWarpValid(bool valid);
    void setProjectBpm(float bpm);
    float projectBpm() const { return projectBpm_; }

    // --- Derived playback policy ------------------------------------------
    double playbackRate() const { return media::playbackRate(policy_, projectBpm_); }
    double beatSeconds() const { return media::beatSeconds(policy_, projectBpm_); }
    double trimInSeconds() const { return media::trimInSeconds(policy_, asset_.durationSeconds); }
    double trimOutSeconds() const { return media::trimOutSeconds(policy_, asset_.durationSeconds); }
    double playStartSeconds() const {
        return media::playStartSeconds(policy_, asset_.durationSeconds);
    }
    bool needsPreciseTrimLoop() const { return media::needsPreciseTrimLoop(policy_); }
    bool usesEngineLoopVideo() const { return media::usesEngineLoopVideo(policy_); }

    /// Asset beat-grid helpers (independent from project tempo).
    double assetGridStepSeconds(double beatsStep) const {
        return metadata_.beatGrid.gridStepSeconds(beatsStep);
    }

    // --- Transport ---------------------------------------------------------
    void play();
    void pause();
    void stop();
    void restart();
    void seek(double seconds);
    /// Advances by wall seconds while playing. Returns true when the playhead wrapped/ended.
    bool advance(double wallSeconds);

    bool playing() const { return playing_; }
    bool ended() const { return clock_.ended; }
    double positionSeconds() const { return clock_.position; }
    /// Source-media seconds. Warp mapping is applied here once the warp engine publishes
    /// an offset; unwarped decks report the raw playhead.
    double sourceSeconds() const { return clock_.position; }
    double beatPosition() const {
        return metadata_.beatGrid.valid() ? metadata_.beatGrid.beatAt(clock_.position) : 0.0;
    }

    const core::TransportClock& clock() const { return clock_; }

    DeckSnapshot snapshot() const;

private:
    double effectiveRate() const;
    void syncClockRange();
    void syncClockRate();

    MediaAsset asset_;
    AssetMetadata metadata_;
    PlaybackPolicy policy_;
    core::TransportClock clock_;
    bool loaded_ = false;
    bool playing_ = false;
    float projectBpm_ = kBpmSyncReference;
};

} // namespace syntetika::media
