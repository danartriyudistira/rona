#pragma once

#include <cstdint>
#include <unordered_map>

namespace rona::render {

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
