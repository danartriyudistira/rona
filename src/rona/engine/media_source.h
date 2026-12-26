#pragma once

#include <cstdint>
#include <unordered_map>

namespace rona::render {

/// Transport sample published by the audio engine for one audio voice/lane. It is the
/// contract that lets a video node connected through `media.audio.timeline ->
/// media.video.timeline` follow the audio timeline (including warp, loop, pause, reverse).
struct MediaTransport {
    double timelineSeconds = 0.0; ///< played timeline position (warp cache seconds / clock)
    double sourceSeconds = 0.0;   ///< source-media position (video frame selection)
    double beat = 0.0;            ///< musical beat for beat-synced visual nodes
    double velocity = 0.0;        ///< timeline rate (0 = paused/frozen, negative = reverse)
    uint64_t generation = 0;
    bool playing = false;
    bool valid = false;
};

/// Stable transport key for one audio lane: `clipId << 32 | audioNodeId` (the same scheme
/// as AudioClipSpec::voiceId); nodeId 0 falls back to clipId for legacy primary lanes.
uint64_t mediaTransportKey(uint64_t clipId, uint32_t audioNodeId);

/// Publishes the whole transport table (called from the audio thread with its scratch map).
void replaceMediaTransports(const std::unordered_map<uint64_t, MediaTransport>& transports);
void clearMediaTransports();
bool lookupMediaTransport(uint64_t key, MediaTransport& out);

/// Registers the `rona_media` source: Rona's own video decoder, independent of OBS's
/// ffmpeg_source, whose frame is chosen by the transport playhead.
///
/// No-op when Rona was built without the FFmpeg development files.
bool registerMediaSource();

/// Replaces the whole set of authoritative playheads (from the audio engine), one entry
/// per clip that currently has a voice. The media sources follow them and seek only when
/// one jumps, which is what removes keyframe-only seeking from normal playback. Replacing
/// the map in one call is what makes a clip that stops being mixed fall back to its own
/// clock instead of freezing on a stale position.
void replaceExternalPlayheads(const std::unordered_map<uint64_t, double>& seconds);

/// Drops every published playhead (project change).
void clearExternalPlayheads();

} // namespace rona::render
