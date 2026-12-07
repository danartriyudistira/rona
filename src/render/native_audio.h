#pragma once

#include <cstdint>
#include <memory>

namespace rona::media {
class AudioCache;
}

namespace rona::render {

/// Bridges a native media source's decoded audio to the mixer. The source publishes its
/// cache when it starts decoding and removes it on destroy; the audio engine looks it up
/// by clip id, so no PCM ever goes through the FFmpeg subprocess for these clips.
void publishNativeAudio(uint64_t clipId, std::shared_ptr<media::AudioCache> cache);
void unpublishNativeAudio(uint64_t clipId);
std::shared_ptr<media::AudioCache> nativeAudio(uint64_t clipId);
void clearNativeAudio();

} // namespace rona::render
