#include "rona/engine/media_source.h"

#if defined(RONA_HAVE_FFMPEG) && defined(RONA_HAVE_OBS)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <obs.h>
#include <graphics/graphics.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "rona/domain/transport_clock.h"
#include "media/audio_cache.h"
#include "rona/engine/native_audio.h"

namespace rona::render {

std::mutex g_transportMutex;
std::unordered_map<uint64_t, MediaTransport> g_transports;

uint64_t mediaTransportKey(uint64_t clipId, uint32_t audioNodeId) {
    if (audioNodeId != 0) return (clipId << 32) | static_cast<uint64_t>(audioNodeId);
    return clipId;
}

void replaceMediaTransports(const std::unordered_map<uint64_t, MediaTransport>& transports) {
    std::lock_guard<std::mutex> lock(g_transportMutex);
    g_transports = transports;
}

void clearMediaTransports() {
    std::lock_guard<std::mutex> lock(g_transportMutex);
    g_transports.clear();
}

bool lookupMediaTransport(uint64_t key, MediaTransport& out) {
    if (key == 0) return false;
    std::lock_guard<std::mutex> lock(g_transportMutex);
    const auto it = g_transports.find(key);
    if (it == g_transports.end() || !it->second.valid) return false;
    out = it->second;
    return true;
}

namespace {

constexpr int64_t kNoSeek = INT64_MIN;
/// A jump bigger than this (seconds) makes the source ask the decoder to seek instead of
/// decoding forward towards the target.
constexpr double kSeekThreshold = 0.40;

// --- playhead shared with the rest of the engine ---------------------------

std::mutex g_playheadMutex;
std::unordered_map<uint64_t, double> g_playheads;

bool externalPlayhead(uint64_t clipId, double& seconds) {
    if (clipId == 0) return false;
    std::lock_guard<std::mutex> lock(g_playheadMutex);
    const auto it = g_playheads.find(clipId);
    if (it == g_playheads.end()) return false;
    seconds = it->second;
    return true;
}

/// One decoded frame in the format the GPU wants, so the graphics thread only uploads.
struct DecodedFrame {
    std::vector<uint8_t> bgra;
    int width = 0;
    int height = 0;
    int64_t ptsNs = 0;
    uint64_t serial = 0;
};

struct MediaSource {
    std::string path;
    uint64_t transportKey = 0;
    uint64_t clipId = 0;

    // Decoder thread.
    std::thread decoder;
    std::atomic<bool> running{false};
    std::atomic<int64_t> seekRequestNs{kNoSeek};
    std::atomic<bool> seekInFlight{false};

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<DecodedFrame> queue;
    std::vector<std::vector<uint8_t>> freeBgraPool; ///< recycled BGRA frame buffers (0 allocs/frame at 1080p60)
    static constexpr size_t kMaxQueued = 16;
    static constexpr size_t kMaxPooledBuffers = 20;
    uint64_t nextSerial = 1;

    // Clock: owned here until the audio engine publishes a playhead for this clip.
    core::TransportClock clock;
    bool primed = false;
    std::chrono::steady_clock::time_point lastTick = std::chrono::steady_clock::now();
    double rate = 1.0;
    double inPoint = 0.0;
    double outPoint = 0.0;
    int clockMode = 0;

    // Render state (graphics thread only).
    gs_texture_t* texture = nullptr;
    uint32_t texWidth = 0;
    uint32_t texHeight = 0;
    uint64_t uploadedSerial = 0;
    DecodedFrame current;
    bool hasCurrent = false;
    int64_t lastPtsNs = kNoSeek;

    int width = 0;
    int height = 0;
    double fps = 30.0;
    double duration = 0.0;
    std::shared_ptr<media::AudioCache> audio;
    std::atomic<int> decodeError{0};

    // Diagnostics (RONA_MEDIA_STATS): is the picture starving or thrashing?
    std::atomic<int64_t> decodedFrames{0};
    std::atomic<int64_t> presentedFrames{0};
    std::atomic<int64_t> seekCount{0};
    std::atomic<int64_t> droppedFrames{0};
    std::atomic<int64_t> tickCount{0};
    double statTimer = 0.0;
    double maxGapMs = 0.0;
    double maxJumpMs = 0.0;
    double lastPublished = -1.0;
    // Reverse playback state: the decoder always decodes forward, so backwards motion
    // primes a short window before the target and walks the buffered queue backwards.
    bool reverseMode = false;
    int64_t lastTargetNs = kNoSeek;
};

int64_t toNs(int64_t pts, AVRational timeBase) {
    if (pts == AV_NOPTS_VALUE) return 0;
    return static_cast<int64_t>(pts * 1000000000.0 * av_q2d(timeBase));
}

struct SwsCache {
    SwsContext* ctx = nullptr;
    int width = 0;
    int height = 0;
    int format = -1;
};

/// Converts a decoded frame to BGRA and pushes it. Called on the decoder thread only.
void pushFrame(MediaSource* self, AVFrame* frame, SwsCache& cache, AVRational timeBase,
               int64_t& dropBeforeNs) {
    if (frame->width <= 0 || frame->height <= 0) return;

    if (!cache.ctx || cache.width != frame->width || cache.height != frame->height ||
        cache.format != frame->format) {
        if (cache.ctx) sws_freeContext(cache.ctx);
        cache.ctx = sws_getContext(frame->width, frame->height,
                                   static_cast<AVPixelFormat>(frame->format), frame->width,
                                   frame->height, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr,
                                   nullptr, nullptr);
        cache.width = frame->width;
        cache.height = frame->height;
        cache.format = frame->format;
        if (!cache.ctx) return;
    }

    DecodedFrame decoded;
    decoded.width = frame->width;
    decoded.height = frame->height;
    decoded.ptsNs = toNs(frame->best_effort_timestamp != AV_NOPTS_VALUE
                             ? frame->best_effort_timestamp
                             : frame->pts,
                         timeBase);
    if (dropBeforeNs != kNoSeek) {
        if (decoded.ptsNs + 1000000 < dropBeforeNs) return; // still before the target
        dropBeforeNs = kNoSeek;                             // landed on/after it
        self->seekInFlight.store(false, std::memory_order_release);
    }
    const size_t neededBytes = static_cast<size_t>(decoded.width) * decoded.height * 4;
    {
        std::lock_guard<std::mutex> lock(self->queueMutex);
        if (!self->freeBgraPool.empty()) {
            decoded.bgra = std::move(self->freeBgraPool.back());
            self->freeBgraPool.pop_back();
        }
    }
    if (decoded.bgra.size() != neededBytes) {
        decoded.bgra.resize(neededBytes);
    }

    uint8_t* dst[4] = {decoded.bgra.data(), nullptr, nullptr, nullptr};
    int dstLinesize[4] = {decoded.width * 4, 0, 0, 0};
    sws_scale(cache.ctx, frame->data, frame->linesize, 0, frame->height, dst, dstLinesize);

    {
        std::unique_lock<std::mutex> lock(self->queueMutex);
        self->queueCv.wait(lock, [self] {
            return !self->running.load() || self->queue.size() < MediaSource::kMaxQueued;
        });
        if (!self->running.load()) return;
        decoded.serial = self->nextSerial++;
        self->decodedFrames.fetch_add(1);
        self->queue.push_back(std::move(decoded));
    }
    self->queueCv.notify_all();
}

// --- audio ---------------------------------------------------------------

/// Resamples a decoded audio frame to 48 kHz stereo float and stores it in the cache.
void pushAudioFrame(MediaSource* self, AVFrame* frame, SwrContext*& resampler,
                    const AVChannelLayout& outLayout, AVRational timeBase) {
    if (!self->audio || frame->nb_samples <= 0) return;

    if (!resampler) {
        AVChannelLayout inLayout{};
        if (frame->ch_layout.nb_channels > 0)
            av_channel_layout_copy(&inLayout, &frame->ch_layout);
        else
            av_channel_layout_default(&inLayout, 2);

        if (swr_alloc_set_opts2(&resampler, &outLayout, AV_SAMPLE_FMT_FLT,
                                media::AudioCache::kSampleRate, &inLayout,
                                static_cast<AVSampleFormat>(frame->format),
                                frame->sample_rate, 0, nullptr) < 0 ||
            swr_init(resampler) < 0) {
            if (resampler) swr_free(&resampler);
            av_channel_layout_uninit(&inLayout);
            return;
        }
        av_channel_layout_uninit(&inLayout);
    }

    const int capacity = static_cast<int>(av_rescale_rnd(
        swr_get_delay(resampler, frame->sample_rate) + frame->nb_samples,
        media::AudioCache::kSampleRate, frame->sample_rate, AV_ROUND_UP));
    std::vector<float> interleaved(static_cast<size_t>(capacity) * 2 + 64, 0.0f);
    uint8_t* out[1] = {reinterpret_cast<uint8_t*>(interleaved.data())};
    const int produced = swr_convert(resampler, out, capacity,
                                     const_cast<const uint8_t**>(frame->data),
                                     frame->nb_samples);
    if (produced <= 0) return;

    const int64_t pts = frame->best_effort_timestamp != AV_NOPTS_VALUE
                            ? frame->best_effort_timestamp
                            : frame->pts;
    const int64_t startFrame =
        pts == AV_NOPTS_VALUE
            ? 0
            : av_rescale_q(pts, timeBase, AVRational{1, media::AudioCache::kSampleRate});

    std::vector<float> left(produced), right(produced);
    for (int i = 0; i < produced; ++i) {
        left[i] = interleaved[static_cast<size_t>(i) * 2];
        right[i] = interleaved[static_cast<size_t>(i) * 2 + 1];
    }
    self->audio->write(startFrame, left.data(), right.data(), produced);
}

void decodeLoop(MediaSource* self) {
    AVFormatContext* format = nullptr;
    if (avformat_open_input(&format, self->path.c_str(), nullptr, nullptr) != 0) {
        std::fprintf(stderr, "rona-media: cannot open %s\n", self->path.c_str());
        self->decodeError.store(1);
        return;
    }
    if (avformat_find_stream_info(format, nullptr) < 0) {
        avformat_close_input(&format);
        self->decodeError.store(1);
        return;
    }

    const int streamIndex =
        av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex < 0) {
        avformat_close_input(&format);
        self->decodeError.store(1);
        return;
    }

    AVStream* stream = format->streams[streamIndex];
    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        avformat_close_input(&format);
        self->decodeError.store(1);
        return;
    }

    AVCodecContext* context = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(context, stream->codecpar);
    // Cap software decode threads per clip to 2 so multi-layer playback on 4-core laptops
    // never oversubscribes the CPU or starves the 48 kHz audio mixer.
    context->thread_count = 2;
    if (avcodec_open2(context, codec, nullptr) < 0) {
        avcodec_free_context(&context);
        avformat_close_input(&format);
        self->decodeError.store(1);
        return;
    }

    self->width = context->width;
    self->height = context->height;
    self->duration = format->duration > 0 ? format->duration / static_cast<double>(AV_TIME_BASE)
                                          : 0.0;
    if (self->audio) self->audio->setDurationSeconds(self->duration);
    if (stream->avg_frame_rate.den > 0) self->fps = av_q2d(stream->avg_frame_rate);
    if (self->fps <= 1.0 || self->fps > 240.0) self->fps = 30.0;

    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    SwsCache sws;
    int64_t dropBeforeNs = kNoSeek;
    bool eof = false;

    // Audio: same demuxer, own decoder, resampled straight into the cache.
    AVStream* audioStream =
        av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0
            ? format->streams[av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0)]
            : nullptr;
    AVCodecContext* audioContext = nullptr;
    SwrContext* resampler = nullptr;
    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, media::AudioCache::kChannels);
    if (audioStream) {
        const AVCodec* audioCodec = avcodec_find_decoder(audioStream->codecpar->codec_id);
        if (audioCodec) {
            audioContext = avcodec_alloc_context3(audioCodec);
            avcodec_parameters_to_context(audioContext, audioStream->codecpar);
            audioContext->thread_count = 1;
            if (avcodec_open2(audioContext, audioCodec, nullptr) < 0) {
                avcodec_free_context(&audioContext);
                audioContext = nullptr;
            }
        }
    }

    while (self->running.load()) {
        const int64_t request = self->seekRequestNs.exchange(kNoSeek);
        if (request != kNoSeek) {
            const int64_t target =
                av_rescale_q(request, AVRational{1, 1000000000}, stream->time_base);
            av_seek_frame(format, streamIndex, target, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(context);
            if (audioContext) avcodec_flush_buffers(audioContext);
            dropBeforeNs = request;
            eof = false;
            self->seekCount.fetch_add(1);
            {
                std::lock_guard<std::mutex> lock(self->queueMutex);
                while (!self->queue.empty()) {
                    if (self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                        !self->queue.front().bgra.empty()) {
                        self->freeBgraPool.push_back(std::move(self->queue.front().bgra));
                    }
                    self->queue.pop_front();
                }
            }
            self->queueCv.notify_all();
        }

        if (eof) {
            self->seekInFlight.store(false, std::memory_order_release);
            // Nothing left to decode until the clock asks for a different position.
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        const int read = av_read_frame(format, packet);
        if (read == AVERROR_EOF) {
            eof = true;
            av_packet_unref(packet);
            continue;
        }
        if (read < 0) break;

        if (audioContext && audioStream && packet->stream_index == audioStream->index) {
            if (avcodec_send_packet(audioContext, packet) == 0) {
                while (avcodec_receive_frame(audioContext, frame) == 0) {
                    pushAudioFrame(self, frame, resampler, outLayout, audioStream->time_base);
                    av_frame_unref(frame);
                }
            }
        }

        if (packet->stream_index == streamIndex) {
            if (avcodec_send_packet(context, packet) == 0) {
                while (avcodec_receive_frame(context, frame) == 0) {
                    pushFrame(self, frame, sws, stream->time_base, dropBeforeNs);
                    av_frame_unref(frame);
                }
            }
        }
        av_packet_unref(packet);
    }

    if (resampler) swr_free(&resampler);
    if (audioContext) avcodec_free_context(&audioContext);
    av_channel_layout_uninit(&outLayout);
    if (sws.ctx) sws_freeContext(sws.ctx);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    avformat_close_input(&format);
}

// --- obs source -----------------------------------------------------------

const char* mediaName(void*) { return "Rona Media"; }

void readSettings(MediaSource* self, obs_data_t* settings) {
    const uint64_t nextClipId = static_cast<uint64_t>(obs_data_get_int(settings, "clip_id"));
    const double nextIn = obs_data_get_double(settings, "in_point");
    const double nextOut = obs_data_get_double(settings, "out_point");
    const int nextMode = static_cast<int>(obs_data_get_int(settings, "play_mode"));
    const int speed = static_cast<int>(obs_data_get_int(settings, "speed_percent"));
    const double nextRate = speed > 0 ? std::clamp(speed / 100.0, 0.01, 8.0) : 1.0;

    const bool rangeJump = (self->clipId != nextClipId) ||
                           (self->primed && self->clock.position < nextIn - 0.02) ||
                           (self->primed && nextOut > nextIn && self->clock.position > nextOut + 0.02);
    self->clipId = nextClipId;
    self->inPoint = nextIn;
    self->outPoint = nextOut;
    self->clockMode = nextMode;
    self->rate = nextRate;
    // Do NOT unconditionally clear `primed`: benign OBS settings updates must never rewind a
    // playing clip back to `inPoint`.
    if (rangeJump) {
        self->primed = false;
        self->reverseMode = false;
        self->lastTargetNs = kNoSeek;
    }
    const char* transportKey = obs_data_get_string(settings, "transport_key");
    uint64_t parsedKey = 0;
    if (transportKey && *transportKey) {
        try {
            parsedKey = std::stoull(transportKey);
        } catch (...) {
            parsedKey = 0;
        }
    }
    self->transportKey = parsedKey;

}

void* mediaCreate(obs_data_t* settings, obs_source_t* source) {
    (void)source;
    auto* self = new MediaSource();
    const char* path = obs_data_get_string(settings, "local_file");
    if (!path || !*path) path = obs_data_get_string(settings, "path");
    self->path = path ? path : "";
    readSettings(self, settings);

    if (self->path.empty()) {
        self->decodeError.store(1);
        return self;
    }

    self->audio = std::make_shared<media::AudioCache>();
    publishNativeAudio(self->clipId, self->audio);
    self->running.store(true);
    self->decoder = std::thread([self] { decodeLoop(self); });
    return self;
}

void mediaUpdate(void* data, obs_data_t* settings) {
    auto* self = static_cast<MediaSource*>(data);
    if (self) readSettings(self, settings);
}

void mediaDestroy(void* data) {
    auto* self = static_cast<MediaSource*>(data);
    unpublishNativeAudio(self->clipId);
    self->running.store(false);
    self->queueCv.notify_all();
    if (self->decoder.joinable()) self->decoder.join();

    obs_enter_graphics();
    if (self->texture) gs_texture_destroy(self->texture);
    self->texture = nullptr;
    obs_leave_graphics();

    delete self;
}

uint32_t mediaWidth(void* data) {
    auto* self = static_cast<MediaSource*>(data);
    return self->width > 0 ? static_cast<uint32_t>(self->width) : 1280;
}

uint32_t mediaHeight(void* data) {
    auto* self = static_cast<MediaSource*>(data);
    return self->height > 0 ? static_cast<uint32_t>(self->height) : 720;
}

void mediaTick(void* data, float seconds) {
    auto* self = static_cast<MediaSource*>(data);
    if (!self || !self->running.load()) return;
    self->tickCount.fetch_add(1);
    if (seconds > 0.0f) self->maxGapMs = std::max(self->maxGapMs, seconds * 1000.0);

    const double mediaEnd = self->duration > 0.0 ? self->duration : self->outPoint;
    const double in = std::clamp(self->inPoint, 0.0, std::max(0.0, mediaEnd));
    double out = self->outPoint > in ? self->outPoint : mediaEnd;
    out = std::clamp(out, in, std::max(in, mediaEnd));
    self->clock.setRange(in, out);
    self->clock.rate = self->rate;
    self->clock.mode = static_cast<core::ClockMode>(std::clamp(self->clockMode, 0, 4));

    // The audio engine's playhead wins when it has one for this clip; otherwise the source
    // runs its own clock so a clip without audio still plays.
    double published = 0.0;
    bool followsEngine = false;
    if (self->transportKey != 0) {
        MediaTransport transport;
        if (lookupMediaTransport(self->transportKey, transport)) {
            published = transport.sourceSeconds;
            followsEngine = true;
        }
    }
    if (!followsEngine) followsEngine = externalPlayhead(self->clipId, published);
    if (std::getenv("RONA_TIMELINE_DEBUG")) {
        static thread_local int debugTick = 0;
        if ((debugTick++ % 60) == 0)
            std::fprintf(stderr,
                         "rona-media: clip=%llu key=%llu follows=%d published=%.3f\n",
                         static_cast<unsigned long long>(self->clipId),
                         static_cast<unsigned long long>(self->transportKey),
                         followsEngine ? 1 : 0, published);
    }
    if (followsEngine) {
        // The engine's clock is the truth: it advances with the audio blocks it has already
        // mixed, so copying it keeps video, audio and every monitor instance on the same
        // playhead. Advancing locally instead accumulates a speed error (the video tick is
        // not the wall clock) and makes the monitors drift apart.
        if (!self->primed || std::fabs(published - self->clock.position) > 0.25) {
            self->clock.seek(published);
            self->primed = true;
        } else {
            self->clock.position = published;
        }
    } else {
        if (!self->primed) {
            self->clock.seek(in);
            self->primed = true;
        } else if (self->rate > 0.0) {
            // No engine voice: advance by measured wall time, not by the nominal tick
            // length (summing tick seconds drifts by a few percent per minute).
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::clamp(
                std::chrono::duration<double>(now - self->lastTick).count(), 0.0, 0.25);
            self->clock.advance(dt);
        }
    }
    self->lastTick = std::chrono::steady_clock::now();

    if (self->lastPublished >= 0.0)
        self->maxJumpMs = std::max(self->maxJumpMs,
                                   std::fabs(self->clock.position - self->lastPublished) * 1000.0);
    self->lastPublished = self->clock.position;

    const int64_t targetNs = static_cast<int64_t>(self->clock.position * 1e9);

    // Direction detection: small decreases mean reverse playback; a large jump is a
    // seek/loop discontinuity and preserves the current direction. When playback turns
    // forward again the decoder needs a fresh forward window at the new target.
    bool switchToForward = false;
    if (self->lastTargetNs != kNoSeek) {
        const int64_t delta = targetNs - self->lastTargetNs;
        constexpr int64_t kJumpLimitNs = 250000000;
        if (delta < -1000000 && delta > -kJumpLimitNs) {
            self->reverseMode = true;
        } else if (delta > 1000000 && delta < kJumpLimitNs) {
            if (self->reverseMode) switchToForward = true;
            self->reverseMode = false;
        }
    }
    self->lastTargetNs = targetNs;

    // Queue a decoder seek and release any decoded look-ahead. The decoder thread blocks
    // in pushFrame() while the queue is full; without draining the queue here it can never
    // wake up to process a loop/trim rewind, leaving video frozen on one frame while audio
    // keeps looping (especially when a warp loop/trim ends before the source EOF).
    auto requestSeek = [self](int64_t targetNs) {
        std::lock_guard<std::mutex> lock(self->queueMutex);
        self->seekInFlight.store(true, std::memory_order_release);
        self->seekRequestNs.store(targetNs, std::memory_order_release);
        self->lastPtsNs = kNoSeek;
        while (!self->queue.empty()) {
            if (self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                !self->queue.front().bgra.empty()) {
                self->freeBgraPool.push_back(std::move(self->queue.front().bgra));
            }
            self->queue.pop_front();
        }
        self->queueCv.notify_all();
    };

    DecodedFrame taken;
    bool gotFrame = false;
    int64_t newest = kNoSeek;
    bool requestForwardSeek = switchToForward;
    if (self->reverseMode) {
        // Walk the decoded window backwards: keep the newest frame at or before target
        // and drop buffered frames ahead of it. A short pre-roll seek refills the window
        // once the target moves before the oldest buffered frame.
        bool needReverseSeek = false;
        {
            std::lock_guard<std::mutex> lock(self->queueMutex);
            while (!self->queue.empty() && self->queue.back().ptsNs > targetNs) {
                if (self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                    !self->queue.back().bgra.empty())
                    self->freeBgraPool.push_back(std::move(self->queue.back().bgra));
                self->queue.pop_back();
            }
            const bool haveBuffered = !self->queue.empty();
            const int64_t bufferedPts = haveBuffered ? self->queue.back().ptsNs : kNoSeek;
            const bool currentPastTarget =
                self->hasCurrent && self->current.ptsNs > targetNs;
            const bool currentBehindTarget =
                !self->hasCurrent || self->current.ptsNs + 2000000 < targetNs;
            if (haveBuffered &&
                (!self->hasCurrent || currentPastTarget || bufferedPts > self->current.ptsNs)) {
                taken = std::move(self->queue.back());
                self->queue.pop_back();
                gotFrame = true;
            } else if (currentPastTarget || (currentBehindTarget && !haveBuffered)) {
                needReverseSeek = true;
            }
            if (!self->queue.empty()) newest = self->queue.back().ptsNs;
        }
        self->queueCv.notify_all();
        if (gotFrame) {
            if (self->hasCurrent &&
                self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                !self->current.bgra.empty())
                self->freeBgraPool.push_back(std::move(self->current.bgra));
            self->current = std::move(taken);
            self->hasCurrent = true;
            self->lastPtsNs = self->current.ptsNs;
            self->presentedFrames.fetch_add(1);
        }
        if (needReverseSeek && !self->seekInFlight.load(std::memory_order_acquire) &&
            self->seekRequestNs.load() == kNoSeek) {
            constexpr int64_t kReversePrerollNs = 200000000; // 0.2 s window before target
            requestSeek(std::max<int64_t>(0, targetNs - kReversePrerollNs));
        }
    } else {
        // Pull every frame that is due; the newest wins so a slow frame never accumulates lag.
        {
            std::lock_guard<std::mutex> lock(self->queueMutex);
            if (!self->queue.empty()) newest = self->queue.back().ptsNs;
            while (!self->queue.empty() && self->queue.front().ptsNs <= targetNs) {
                if (gotFrame && self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                    !taken.bgra.empty()) {
                    self->freeBgraPool.push_back(std::move(taken.bgra));
                }
                taken = std::move(self->queue.front());
                self->queue.pop_front();
                if (gotFrame) self->droppedFrames.fetch_add(1);
                gotFrame = true;
            }
            if (gotFrame && self->hasCurrent &&
                self->freeBgraPool.size() < MediaSource::kMaxPooledBuffers &&
                !self->current.bgra.empty()) {
                self->freeBgraPool.push_back(std::move(self->current.bgra));
            }
        }
        self->queueCv.notify_all();

        if (gotFrame) {
            self->current = std::move(taken);
            self->hasCurrent = true;
            self->lastPtsNs = self->current.ptsNs;
            self->presentedFrames.fetch_add(1);
        }

        // Ask the decoder to jump only for real discontinuities (first frame, loop, scrub),
        // and never overwrite/cancel a seek that is currently in flight on the decoder thread.
        const int64_t anchor = self->lastPtsNs != kNoSeek ? self->lastPtsNs : newest;
        const bool farBehind = anchor != kNoSeek &&
                               targetNs - anchor > static_cast<int64_t>(kSeekThreshold * 1e9);
        const bool farAhead = anchor != kNoSeek &&
                              anchor - targetNs > static_cast<int64_t>(kSeekThreshold * 1e9);
        if ((requestForwardSeek || !self->hasCurrent || farBehind || farAhead) &&
            !self->seekInFlight.load(std::memory_order_acquire)) {
            if (self->seekRequestNs.load() == kNoSeek) requestSeek(targetNs);
        }
    }

    if (std::getenv("RONA_MEDIA_STATS")) {
        self->statTimer += seconds;
        if (self->statTimer >= 1.0) {
            size_t queued = 0;
            {
                std::lock_guard<std::mutex> lock(self->queueMutex);
                queued = self->queue.size();
            }
            std::fprintf(stderr,
                         "media clip=%llu src=%p ticks=%lld decoded=%lld presented=%lld "
                         "dropped=%lld seeks=%lld queued=%zu pos=%.3f published=%.3f err=%.3f "
                         "engine=%d paused=%d gapmax=%.1fms jumpmax=%.1fms\n",
                         static_cast<unsigned long long>(self->clipId), static_cast<void*>(self),
                         static_cast<long long>(self->tickCount.exchange(0)),
                         static_cast<long long>(self->decodedFrames.exchange(0)),
                         static_cast<long long>(self->presentedFrames.exchange(0)),
                         static_cast<long long>(self->droppedFrames.exchange(0)),
                         static_cast<long long>(self->seekCount.exchange(0)), queued,
                         self->clock.position, published,
                         published - self->clock.position, followsEngine ? 1 : 0,
                         self->clock.velocity() == 0.0 ? 1 : 0, self->maxGapMs, self->maxJumpMs);
            self->statTimer = 0.0;
            self->maxGapMs = 0.0;
            self->maxJumpMs = 0.0;
        }
    }
}

void mediaRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* self = static_cast<MediaSource*>(data);
    if (!self || !self->hasCurrent) return;

    if (self->uploadedSerial != self->current.serial) {
        const uint32_t width = static_cast<uint32_t>(self->current.width);
        const uint32_t height = static_cast<uint32_t>(self->current.height);
        if (!self->texture || self->texWidth != width || self->texHeight != height) {
            if (self->texture) gs_texture_destroy(self->texture);
            // Dynamic upload target: gs_texture_set_image() only updates dynamic textures;
            // an immutable create-with-data texture stays on its first frame forever.
            self->texture =
                gs_texture_create(width, height, GS_BGRA, 1, nullptr, GS_DYNAMIC);
            self->texWidth = width;
            self->texHeight = height;
            self->uploadedSerial = 0;
        }
        if (self->texture) {
            gs_texture_set_image(self->texture, self->current.bgra.data(), width * 4, false);
            self->uploadedSerial = self->current.serial;
        }
    }

    if (self->texture) {
        gs_effect_t* base = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        if (base) {
            while (gs_effect_loop(base, "Draw"))
                obs_source_draw(self->texture, 0, 0, 0, 0, false);
        }
    }
}

const obs_source_info kMediaInfo = [] {
    obs_source_info info{};
    info.id = "rona_media";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = mediaName;
    info.create = mediaCreate;
    info.update = mediaUpdate;
    info.destroy = mediaDestroy;
    info.get_width = mediaWidth;
    info.get_height = mediaHeight;
    info.video_tick = mediaTick;
    info.video_render = mediaRender;
    return info;
}();

} // namespace

bool registerMediaSource() {
    obs_register_source(&kMediaInfo);
    return true;
}

void replaceExternalPlayheads(const std::unordered_map<uint64_t, double>& seconds) {
    std::lock_guard<std::mutex> lock(g_playheadMutex);
    g_playheads = seconds;
}

void clearExternalPlayheads() {
    {
        std::lock_guard<std::mutex> lock(g_playheadMutex);
        g_playheads.clear();
    }
    clearMediaTransports();
}

} // namespace rona::render

#else

namespace rona::render {

bool registerMediaSource() { return false; }
void replaceExternalPlayheads(const std::unordered_map<uint64_t, double>&) {}
void clearExternalPlayheads() {}
uint64_t mediaTransportKey(uint64_t clipId, uint32_t audioNodeId) {
    if (audioNodeId != 0) return (clipId << 32) | static_cast<uint64_t>(audioNodeId);
    return clipId;
}
void replaceMediaTransports(const std::unordered_map<uint64_t, MediaTransport>&) {}
void clearMediaTransports() {}
bool lookupMediaTransport(uint64_t, MediaTransport&) { return false; }

} // namespace rona::render

#endif
