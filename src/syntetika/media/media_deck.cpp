#include "syntetika/media/media_deck.h"

#include <algorithm>
#include <cmath>

namespace syntetika::media {

void MediaDeck::loadAsset(MediaAsset asset, AssetMetadata metadata) {
    asset_ = std::move(asset);
    metadata_ = std::move(metadata);
    loaded_ = asset_.valid();
    playing_ = false;
    policy_ = PlaybackPolicy{};
    policy_.media_source = loaded_;
    policy_.audio_only = loaded_ && asset_.audioOnly();
    policy_.warp_valid = metadata_.hasWarpMap();

    // Asset metadata provides the initial trim/cue; the deck may then override them
    // without mutating the asset metadata unless setTrim/setCueSeconds is called.
    policy_.in_point = metadata_.trimInSeconds > 0.0
                           ? static_cast<float>(metadata_.trimInSeconds)
                           : -1.0f;
    policy_.out_point = metadata_.trimOutSeconds > 0.0
                            ? static_cast<float>(metadata_.trimOutSeconds)
                            : -1.0f;
    policy_.cue_point =
        metadata_.cueSeconds >= 0.0 ? static_cast<float>(metadata_.cueSeconds) : -1.0f;

    clock_ = core::TransportClock{};
    syncClockRange();
    clock_.mode = clockModeFor(policy_.play_mode);
    clock_.seek(playStartSeconds());
    syncClockRate();
}

void MediaDeck::unload() {
    asset_ = MediaAsset{};
    metadata_ = AssetMetadata{};
    policy_ = PlaybackPolicy{};
    clock_ = core::TransportClock{};
    loaded_ = false;
    playing_ = false;
}

void MediaDeck::setMetadata(AssetMetadata metadata) {
    metadata_ = std::move(metadata);
    // A warp map changes how picture/audio follow the engine; keep policy in sync.
    policy_.warp_valid = metadata_.hasWarpMap();
}

void MediaDeck::setTrim(double inSeconds, double outSeconds) {
    const double duration = asset_.durationSeconds;
    double in = std::clamp(inSeconds, 0.0, duration > 0.0 ? duration : std::max(0.0, inSeconds));
    if (!std::isfinite(in)) in = 0.0;
    double out = outSeconds > in ? outSeconds : (duration > 0.0 ? duration : in);
    if (!std::isfinite(out)) out = duration > 0.0 ? duration : in;
    if (duration > 0.0) out = std::clamp(out, 0.0, duration);
    if (out < in) out = in;

    policy_.in_point = static_cast<float>(in);
    policy_.out_point = static_cast<float>(out);
    metadata_.trimInSeconds = in;
    metadata_.trimOutSeconds = out;
    syncClockRange();
}

void MediaDeck::setCueSeconds(double seconds) {
    double cue = seconds;
    if (!std::isfinite(cue) || cue < 0.0) {
        policy_.cue_point = -1.0f;
        metadata_.cueSeconds = -1.0;
        if (!playing_) clock_.seek(playStartSeconds());
        return;
    }
    if (asset_.durationSeconds > 0.0) cue = std::clamp(cue, 0.0, asset_.durationSeconds);
    policy_.cue_point = static_cast<float>(cue);
    metadata_.cueSeconds = cue;
    // Like a deck's cue standby: while stopped, setting the cue parks the playhead there.
    if (!playing_) clock_.seek(playStartSeconds());
}

void MediaDeck::setPlayMode(PlayMode mode) {
    policy_.play_mode = mode;
    clock_.mode = clockModeFor(mode);
    clock_.ended = false;
}

void MediaDeck::setDirection(int direction) {
    policy_.direction = std::clamp(direction, 0, 3);
    // Bounce/Random let the clock flip direction while running; only explicit reverse pins
    // the starting direction here.
    clock_.direction = policy_.direction == 1 ? -1 : 1;
    if (policy_.direction != 2) clock_.ended = false;
}

void MediaDeck::setTransportMode(int mode) {
    policy_.transport_mode = std::clamp(mode, 0, 2);
    syncClockRate();
}

void MediaDeck::setSpeed(float speed) {
    policy_.speed = std::clamp(speed, 0.01f, 2.0f);
    syncClockRate();
}

void MediaDeck::setBpmMultiplier(float multiplier) {
    policy_.bpm_multiplier = std::max(0.0f, multiplier);
    syncClockRate();
}

void MediaDeck::setWarpValid(bool valid) {
    policy_.warp_valid = valid;
}

void MediaDeck::setProjectBpm(float bpm) {
    projectBpm_ = std::clamp(bpm > 0.0f ? bpm : kBpmSyncReference, 1.0f, 400.0f);
    syncClockRate();
}

double MediaDeck::effectiveRate() const {
    if (!playing_ || policy_.direction == 2) return 0.0;
    if (policy_.transport_mode == kTransportManual) return 0.0;
    return static_cast<double>(playbackRate());
}

void MediaDeck::syncClockRange() {
    const double in = trimInSeconds();
    double out = trimOutSeconds();
    if (out <= in) out = in;
    clock_.setRange(in, out);
}

void MediaDeck::syncClockRate() {
    clock_.rate = effectiveRate();
    clock_.mode = clockModeFor(policy_.play_mode);
}

void MediaDeck::play() {
    if (!loaded_) return;
    if (clock_.ended) {
        clock_.seek(playStartSeconds());
        clock_.ended = false;
    }
    playing_ = true;
    syncClockRate();
}

void MediaDeck::pause() {
    playing_ = false;
    syncClockRate();
}

void MediaDeck::stop() {
    playing_ = false;
    clock_.seek(playStartSeconds());
    syncClockRate();
}

void MediaDeck::restart() {
    clock_.seek(playStartSeconds());
    clock_.ended = false;
}

void MediaDeck::seek(double seconds) {
    if (!loaded_) return;
    clock_.seek(seconds);
}

bool MediaDeck::advance(double wallSeconds) {
    if (!loaded_ || !playing_ || !(wallSeconds > 0.0)) return false;
    const double rate = effectiveRate();
    if (rate <= 0.0) return false;
    clock_.rate = rate;
    return clock_.advance(wallSeconds);
}

DeckSnapshot MediaDeck::snapshot() const {
    DeckSnapshot out;
    out.loaded = loaded_;
    out.assetId = asset_.id;
    out.path = asset_.path;
    out.durationSeconds = asset_.durationSeconds;
    out.positionSeconds = clock_.position;
    out.trimInSeconds = trimInSeconds();
    out.trimOutSeconds = trimOutSeconds();
    out.cueSeconds = metadata_.cueSeconds;
    out.playbackRate = playbackRate();
    out.beat = beatPosition();
    out.beatSeconds = beatSeconds();
    out.playing = playing_;
    out.ended = clock_.ended;
    out.needsPreciseTrimLoop = needsPreciseTrimLoop();
    out.usesEngineLoopVideo = usesEngineLoopVideo();
    out.playMode = policy_.play_mode;
    out.direction = policy_.direction;
    out.transportMode = policy_.transport_mode;
    return out;
}

} // namespace syntetika::media
