#pragma once

#include <cstdint>

namespace rona::render {

/// Registers the `rona_media` source: Rona's own video decoder, independent of OBS's
/// ffmpeg_source, whose frame is chosen by the transport playhead.
///
/// No-op when Rona was built without the FFmpeg development files.
bool registerMediaSource();

/// Publishes the authoritative playhead for a clip (from the audio engine). The media
/// source follows it and seeks when it jumps, which is what removes keyframe-only
/// seeking from normal playback.
void setExternalPlayhead(uint64_t clipId, double seconds);

/// Drops every published playhead (project change).
void clearExternalPlayheads();

} // namespace rona::render
