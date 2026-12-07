#include "render/media_source.h"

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
#include <vector>

#include <obs.h>
#include <graphics/graphics.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace rona::render {
namespace {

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

    // Decoder thread.
    std::thread decoder;
    std::atomic<bool> running{false};
    std::thread::id decoderThread;

    // Frames leave the decoder here; the graphics thread takes the newest due frame.
    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<DecodedFrame> queue;
    static constexpr size_t kMaxQueued = 8;
    uint64_t nextSerial = 1;

    // Render state (graphics thread only).
    gs_texture_t* texture = nullptr;
    uint64_t uploadedSerial = 0;

    // Playhead for the skeleton: advances with obs ticks.
    int64_t clockNs = 0;
    bool clockStarted = false;
    DecodedFrame current;
    bool hasCurrent = false;

    int width = 0;
    int height = 0;
    double fps = 30.0;
    double duration = 0.0;
    std::atomic<int> decodeError{0};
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
void pushFrame(MediaSource* self, AVFrame* frame, SwsCache& cache, AVRational timeBase) {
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
    decoded.bgra.resize(static_cast<size_t>(decoded.width) * decoded.height * 4);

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
        self->queue.push_back(std::move(decoded));
    }
    self->queueCv.notify_all();
}

void decodeLoop(MediaSource* self) {
    self->decoderThread = std::this_thread::get_id();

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
    context->thread_count = 0;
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
    if (stream->avg_frame_rate.den > 0)
        self->fps = av_q2d(stream->avg_frame_rate);
    if (self->fps <= 1.0 || self->fps > 240.0) self->fps = 30.0;

    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    SwsCache sws;

    while (self->running.load()) {
        const int read = av_read_frame(format, packet);
        if (read == AVERROR_EOF) {
            // Skeleton behaviour: loop the file at EOF.
            avcodec_flush_buffers(context);
            av_seek_frame(format, streamIndex, 0, AVSEEK_FLAG_BACKWARD);
            av_packet_unref(packet);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (read < 0) break;

        if (packet->stream_index == streamIndex) {
            if (avcodec_send_packet(context, packet) == 0) {
                while (avcodec_receive_frame(context, frame) == 0) {
                    pushFrame(self, frame, sws, stream->time_base);
                    av_frame_unref(frame);
                }
            }
        }
        av_packet_unref(packet);
    }

    if (sws.ctx) sws_freeContext(sws.ctx);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    avformat_close_input(&format);
}

// --- obs source -----------------------------------------------------------

const char* mediaName(void*) { return "Rona Media"; }

void* mediaCreate(obs_data_t* settings, obs_source_t* source) {
    (void)source;
    auto* self = new MediaSource();
    const char* path = obs_data_get_string(settings, "local_file");
    if (!path || !*path) path = obs_data_get_string(settings, "path");
    self->path = path ? path : "";

    if (self->path.empty()) {
        self->decodeError.store(1);
        return self;
    }

    self->running.store(true);
    self->decoder = std::thread([self] { decodeLoop(self); });
    return self;
}

void mediaDestroy(void* data) {
    auto* self = static_cast<MediaSource*>(data);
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
    if (!self) return;

    std::deque<DecodedFrame> taken;
    {
        std::lock_guard<std::mutex> lock(self->queueMutex);
        if (!self->clockStarted && !self->queue.empty()) {
            self->clockNs = self->queue.front().ptsNs;
            self->clockStarted = true;
        }
        if (self->clockStarted) self->clockNs += static_cast<int64_t>(seconds * 1e9);
        while (!self->queue.empty() && self->queue.front().ptsNs <= self->clockNs) {
            taken.push_back(std::move(self->queue.front()));
            self->queue.pop_front();
        }
    }
    self->queueCv.notify_all();

    if (!taken.empty()) {
        self->current = std::move(taken.back());
        self->hasCurrent = true;
    }
}

void mediaRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* self = static_cast<MediaSource*>(data);
    if (!self || !self->hasCurrent) return;

    if (self->uploadedSerial != self->current.serial) {
        if (self->texture) {
            gs_texture_destroy(self->texture);
            self->texture = nullptr;
        }
        const uint8_t* planes[1] = {self->current.bgra.data()};
        self->texture = gs_texture_create(static_cast<uint32_t>(self->current.width),
                                          static_cast<uint32_t>(self->current.height),
                                          GS_BGRA, 1, planes, 0);
        self->uploadedSerial = self->current.serial;
    }
    if (self->texture) {
        // obs_source_draw needs an active effect, so run the base effect for one pass.
        gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        if (effect) {
            while (gs_effect_loop(effect, "Draw"))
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

} // namespace rona::render

#else

namespace rona::render {

bool registerMediaSource() { return false; }

} // namespace rona::render

#endif
