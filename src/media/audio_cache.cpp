#include "media/audio_cache.h"

#include <algorithm>
#include <cstring>

namespace rona::media {

AudioCache::AudioCache(size_t maxChunks) : maxChunks_(std::max<size_t>(2, maxChunks)) {}

void AudioCache::setDurationSeconds(double seconds) {
    durationFrames_.store(static_cast<int64_t>(std::max(0.0, seconds) * kSampleRate));
}

double AudioCache::durationSeconds() const {
    return static_cast<double>(durationFrames_.load()) / kSampleRate;
}

void AudioCache::write(int64_t startFrame, const float* left, const float* right,
                       int frames) {
    if (frames <= 0 || startFrame < 0) return;
    std::lock_guard<std::mutex> lock(mutex_);

    int written = 0;
    while (written < frames) {
        const int64_t frame = startFrame + written;
        const int64_t chunk = chunkIndex(frame);
        const int offset = static_cast<int>(frame - chunk * kChunkFrames);
        const int count = std::min(frames - written, kChunkFrames - offset);

        auto it = chunks_.find(chunk);
        if (it == chunks_.end()) {
            it = chunks_.emplace(chunk, std::vector<float>(kChunkFrames * 2, 0.0f)).first;
            lru_.push_front(chunk);
            while (chunks_.size() > maxChunks_ && !lru_.empty()) {
                const int64_t victim = lru_.back();
                lru_.pop_back();
                if (chunks_.erase(victim) > 0) break;
            }
        } else {
            lru_.remove(chunk);
            lru_.push_front(chunk);
        }

        std::memcpy(it->second.data() + offset, left + written,
                    static_cast<size_t>(count) * sizeof(float));
        std::memcpy(it->second.data() + kChunkFrames + offset, right + written,
                    static_cast<size_t>(count) * sizeof(float));
        written += count;
    }

    if (startFrame + frames > durationFrames_.load())
        durationFrames_.store(startFrame + frames);
    if (wanted_.load() >= startFrame && wanted_.load() < startFrame + frames) wanted_.store(-1);
}

void AudioCache::read(int channel, int64_t startFrame, int count, float* out) const {
    if (!out || count <= 0) return;
    std::fill(out, out + count, 0.0f);
    if (startFrame < 0) {
        const int skip = static_cast<int>(std::min<int64_t>(-startFrame, count));
        out += skip;
        startFrame = 0;
        count -= skip;
        if (count <= 0) return;
    }

    const int plane = channel == 0 ? 0 : 1;
    int64_t missing = -1;
    int done = 0;

    std::lock_guard<std::mutex> lock(mutex_);
    while (done < count) {
        const int64_t frame = startFrame + done;
        const int64_t chunk = chunkIndex(frame);
        const int offset = static_cast<int>(frame - chunk * kChunkFrames);
        const int take = std::min(count - done, kChunkFrames - offset);

        const auto it = chunks_.find(chunk);
        if (it == chunks_.end()) {
            if (missing < 0) missing = chunk * kChunkFrames;
            done += take;
            continue;
        }
        std::memcpy(out + done,
                    it->second.data() + plane * kChunkFrames + offset,
                    static_cast<size_t>(take) * sizeof(float));
        done += take;
    }
    wanted_.store(missing);
}

void AudioCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    chunks_.clear();
    lru_.clear();
    wanted_.store(-1);
}

int64_t NativePcmReader::frames() const {
    if (!cache_) return 0;
    return static_cast<int64_t>(cache_->durationSeconds() * AudioCache::kSampleRate);
}

void NativePcmReader::read(int channel, int64_t startFrame, int count, float* out) const {
    if (!cache_) {
        if (out && count > 0) std::fill(out, out + count, 0.0f);
        return;
    }
    cache_->read(channel, startFrame, count, out);
}

} // namespace rona::media
