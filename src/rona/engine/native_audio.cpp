#include "rona/engine/native_audio.h"

#include <mutex>
#include <unordered_map>

namespace rona::render {
namespace {

std::mutex g_mutex;
std::unordered_map<uint64_t, std::shared_ptr<media::AudioCache>> g_caches;

} // namespace

void publishNativeAudio(uint64_t clipId, std::shared_ptr<media::AudioCache> cache) {
    if (clipId == 0) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (cache)
        g_caches[clipId] = std::move(cache);
    else
        g_caches.erase(clipId);
}

void unpublishNativeAudio(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_caches.erase(clipId);
}

std::shared_ptr<media::AudioCache> nativeAudio(uint64_t clipId) {
    if (clipId == 0) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_caches.find(clipId);
    return it != g_caches.end() ? it->second : nullptr;
}

void clearNativeAudio() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_caches.clear();
}

} // namespace rona::render
