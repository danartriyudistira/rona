#pragma once

namespace rona::render {

/// Registers the `rona_media` source: Rona's own video decoder, independent of OBS's
/// ffmpeg_source. It exists so the frame can later be chosen by the transport clock
/// instead of by keyframe seeks.
///
/// No-op when Rona was built without the FFmpeg development files.
bool registerMediaSource();

} // namespace rona::render
