#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "syntetika/core/transport_clock.h"

namespace syntetika::media {

/// Reference tempo for BPM Sync: at 120 BPM a multiplier of 1 plays at native speed.
inline constexpr float kBpmSyncReference = 120.0f;

/// Playback modes of a media deck. Values are kept stable for serialisation.
enum class PlayMode : int { Loop = 0, Bounce = 1, Random = 2, OnceClear = 3, OnceHold = 4 };

/// Transport selectors: timeline speed, BPM-synced multiplier, or manual scrub/freeze.
inline constexpr int kTransportTimeline = 0;
inline constexpr int kTransportBpm = 1;
inline constexpr int kTransportManual = 2;

/// Maps a deck play mode to the transport clock's wrap behaviour explicitly. The clock enum
/// order intentionally differs from the RONA model enum, so never rely on a raw cast.
inline core::ClockMode clockModeFor(PlayMode mode) {
    switch (mode) {
    case PlayMode::Loop:
        return core::ClockMode::Loop;
    case PlayMode::Bounce:
        return core::ClockMode::Bounce;
    case PlayMode::Random:
        return core::ClockMode::Random;
    case PlayMode::OnceClear:
        return core::ClockMode::OnceClear;
    case PlayMode::OnceHold:
        return core::ClockMode::OnceHold;
    }
    return core::ClockMode::Loop;
}

/// Plain playback configuration of a media deck/clip. It carries no RONA source JSON or
/// UI state; the RONA Clip adapter fills this from its model, and the standalone player
/// fills it from a MediaAsset/Deck.
struct PlaybackPolicy {
    float speed = 1.0f;           ///< Timeline playback rate (0.01..2.0)
    float bpm_multiplier = 1.0f;  ///< BPM Sync multiplier; 0 = frozen
    int transport_mode = kTransportTimeline;
    int direction = 0;            ///< 0 forward, 1 reverse, 2 pause, 3 random direction
    PlayMode play_mode = PlayMode::Loop;
    float in_point = -1.0f;       ///< Trim In seconds; negative = media start
    float out_point = -1.0f;      ///< Trim Out seconds; <=0 = media end
    float cue_point = -1.0f;      ///< Play start seconds; negative = start at In
    bool media_source = false;    ///< Source is a media file (ffmpeg/vlc/rona_media/video)
    bool audio_only = false;      ///< Media container has no video stream
    bool warp_valid = false;      ///< A valid warp map already drives the engine clock
    float pitch = 1.0f;           ///< Pitch multiplier for time-stretching
    int stretch_mode = 0;         ///< 0 auto, 1 native/off, 2 always stretch
    /// Beat-loop span in project beats (0 = off). Legacy Clip params beat_loop/beats are
    /// compiled into this so ClipGraph media.audio lanes honour the same loop span.
    float beat_loop_beats = 0.0f;
};

/// Rate sent to the media source. Timeline uses speed. BPM Sync follows the project tempo:
/// multiplier 1 is native speed at 120 BPM, and changing BPM scales audio and video
/// together (clamped to 0.01x..2.0x so both stay in lock-step). Zero means freeze.
inline float playbackRate(const PlaybackPolicy& policy, float bpm = kBpmSyncReference) {
    if (policy.transport_mode == kTransportBpm) {
        if (policy.bpm_multiplier <= 0.0f) return 0.0f;
        const float syncBpm = std::clamp(bpm, 1.0f, 400.0f);
        return std::clamp(policy.bpm_multiplier * (syncBpm / kBpmSyncReference), 0.01f, 2.0f);
    }
    return std::clamp(policy.speed, 0.01f, 2.0f);
}

/// OBS media source speed_percent. A freeze (rate 0) uses 100% and is paused by the host.
inline int speedPercent(const PlaybackPolicy& policy, float bpm = kBpmSyncReference) {
    const float rate = playbackRate(policy, bpm);
    if (rate <= 0.0f) return 100;
    return std::clamp(static_cast<int>(std::lround(rate * 100.0f)), 1, 200);
}

/// Trim window in source-media seconds. `duration` <= 0 means "unknown": an open Out falls
/// back to the explicit out_point (or the In when there is none).
inline double trimInSeconds(const PlaybackPolicy& policy, double duration = 0.0) {
    double in = policy.in_point >= 0.0f ? static_cast<double>(policy.in_point) : 0.0;
    if (!std::isfinite(in)) in = 0.0;
    in = std::max(0.0, in);
    if (duration > 0.0) in = std::clamp(in, 0.0, duration);
    return in;
}

inline double trimOutSeconds(const PlaybackPolicy& policy, double duration) {
    const double in = trimInSeconds(policy, duration);
    double out = policy.out_point > 0.0f ? static_cast<double>(policy.out_point)
                                         : (duration > 0.0 ? duration : in);
    if (!std::isfinite(out)) out = duration > 0.0 ? duration : in;
    if (duration > 0.0) out = std::clamp(out, 0.0, duration);
    return std::max(in, out);
}

/// Where playback begins on trigger/restart: the explicit cue when set, otherwise trim In.
/// Always clamped into the active trim window.
inline double playStartSeconds(const PlaybackPolicy& policy, double duration = 0.0) {
    const double in = trimInSeconds(policy, duration);
    const double out = trimOutSeconds(policy, duration);
    double start = policy.cue_point >= 0.0f ? static_cast<double>(policy.cue_point) : in;
    if (!std::isfinite(start)) start = in;
    return std::clamp(start, in, std::max(in, out));
}

/// Trimmed length in media seconds.
inline double trimLengthSeconds(const PlaybackPolicy& policy, double duration) {
    const double in = trimInSeconds(policy, duration);
    return std::max(0.0, trimOutSeconds(policy, duration) - in);
}

/// Media seconds occupied by one project beat in the clip's source timeline at its current
/// playback rate. Trimming a loop to whole multiples of this keeps every repeat on grid.
inline double beatSeconds(const PlaybackPolicy& policy, float projectBpm = kBpmSyncReference) {
    const double rate =
        std::clamp(static_cast<double>(playbackRate(policy, projectBpm)), 0.01, 2.0);
    const double bpm = std::clamp(static_cast<double>(projectBpm), 1.0, 400.0);
    return rate * 60.0 / bpm;
}

/// True for a forward Loop media clip playing a trimmed range. Those repeats must stay
/// beat-accurate and are driven by the engine clock + native media decoder instead of an
/// OBS ffmpeg source whose trim boundary is chased by UI-thread keyframe seeks.
inline bool needsPreciseTrimLoop(const PlaybackPolicy& policy) {
    if (policy.play_mode != PlayMode::Loop || policy.direction != 0) return false;
    if (policy.transport_mode == kTransportManual) return false;
    if (!policy.media_source) return false;
    if (policy.in_point <= 0.015f && policy.out_point <= 0.0f) return false;
    if (policy.transport_mode == kTransportBpm && policy.bpm_multiplier <= 0.0f) return false;
    if (policy.warp_valid) return false;
    return true;
}

/// Forward Loop media clips with a picture render through the native media decoder, both
/// trimmed and untrimmed. Letting OBS's ffmpeg_source loop natively puts the video on a
/// second clock (container/video duration) while AudioEngine loops on the audio cache
/// duration; the two loop points drift apart over repeated cycles, and chasing them with
/// UI-thread keyframe seeks makes the picture fall progressively behind the audio.
/// Audio-only files still use the engine clock but need no video decoder swap.
inline bool usesEngineLoopVideo(const PlaybackPolicy& policy) {
    if (!policy.media_source || policy.audio_only) return false;
    if (policy.play_mode != PlayMode::Loop || policy.direction != 0) return false;
    if (policy.transport_mode == kTransportManual) return false;
    if (policy.transport_mode == kTransportBpm && policy.bpm_multiplier <= 0.0f) return false;
    if (policy.warp_valid) return false;
    return true;
}

/// True when the audio has to be time-stretched (pitch preserved) instead of native rate.
inline bool needsStretch(const PlaybackPolicy& policy, float bpm = kBpmSyncReference) {
    if (policy.stretch_mode == 1) return false;
    if (policy.stretch_mode == 2) return true;
    const float rate = playbackRate(policy, bpm);
    return std::fabs(rate - 1.0f) > 0.001f || std::fabs(policy.pitch - 1.0f) > 0.001f;
}

} // namespace syntetika::media
