#include "rona/domain/platform_sources.h"
#include "nodes/runtime/node_graph_source.h"
#include "nodes/runtime/node_graph_preview.h"
#include "rona/engine/media_source.h"
#include "nodes/runtime/audio_runtime.h"
#include "rona/engine/audio_engine.h"

#if defined(RONA_HAVE_OBS)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <obs.h>
#include <graphics/graphics.h>
#include <util/platform.h>

#include <QBrush>
#include <QColor>
#include <QImage>
#include <QImageReader>
#include <QFileInfo>
#include <QLinearGradient>
#include <QRadialGradient>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#if defined(RONA_HAVE_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}
#endif

#include "nodes/runtime/svg_animation.h"
#include "engine3d/engine3d.h"
#include "nodes/modules/visual/3d/generative_geometry.h"
#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"
#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/midi/midi_fx.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/utility/utility_control.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "rona/platform/midi_input.h"
#include "rona/platform/midi_output.h"
#include "rona/platform/perf_metrics.h"
#include "nodes/modules/visual/particles/particle_pipeline.h"
#include "nodes/modules/visual/particles/particle_life.h"
#include "nodes/modules/visual/source/particle_morph.h"
#include "nodes/modules/visual/source/hypercube.h"
#include "nodes/modules/visual/source/typography.h"
#include "media/audio_spectrum.h"

namespace rona::render {
namespace {

using core::CompiledGraph;
using core::NodeGraph;
using core::NodeTypeSpec;
using namespace rona::nodes;
namespace engine3d = rona::engine3d;

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 720;
constexpr int kMaxDimension = 4096;
constexpr float kAudioBlockSeconds = 1.0f / 48000.0f;
constexpr int kNodeGraphAudioBlockFrames = 512;

// --- parameters -----------------------------------------------------------

float paramFloat(const core::json& params, const char* key, float fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}

QString paramString(const core::json& params, const char* key, const char* fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                                 : QString::fromUtf8(fallback);
}

/// Asset path for media.video/media_clip nodes: params.asset first, then data.source
/// local_file for graphs saved before the asset param existed.
QString nodeVideoAssetPath(const core::NodeGraphNode& node) {
    QString asset = paramString(node.params, "asset", "");
    if (!asset.isEmpty()) return asset;
    if (node.data.is_object() && node.data.contains("source") &&
        node.data["source"].is_object()) {
        const core::json& source = node.data["source"];
        if (source.contains("settings") && source["settings"].is_object()) {
            const auto file = source["settings"].find("local_file");
            if (file != source["settings"].end() && file->is_string())
                return QString::fromStdString(file->get<std::string>());
        }
    }
    return {};
}

bool paramBool(const core::json& params, const char* key, bool fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

QColor paramColor(const core::json& params, const char* key, const char* fallback) {
    QColor color(paramString(params, key, fallback));
    return color.isValid() ? color : QColor(fallback);
}

float clamp(float v, float low, float high) { return std::max(low, std::min(high, v)); }

// --- visual graph ---------------------------------------------------------

QImage makeNoiseTile(uint32_t seed) {
    QImage tile(256, 256, QImage::Format_ARGB32_Premultiplied);
    uint32_t state = seed ? seed : 0x9e3779b9u;
    for (int y = 0; y < tile.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(tile.scanLine(y));
        for (int x = 0; x < tile.width(); ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const int v = static_cast<int>(state & 0xFF);
            row[x] = qRgba(v, v, v, 255);
        }
    }
    return tile;
}

/// Pictures for the Image node are loaded once and kept; a graph re-renders every frame
/// and re-reading the file would stall the video thread. The key includes size and mtime,
/// so replacing the file on disk picks it up without a restart.
#if defined(RONA_HAVE_FFMPEG)
/// Background video frame feed for media.video/media_clip nodes in NodeGraphSource and the
/// Node Editor preview. Decodes sequentially at the source frame rate, looping at EOF, and
/// publishes the latest RGBA frame; the preview/renderer just draws the latest image.
class NodeVideoFeed {
public:
    explicit NodeVideoFeed(std::string path) : path_(std::move(path)) {
        worker_ = std::thread([this] { run(); });
    }
    ~NodeVideoFeed() {
        stop_.store(true, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
    }
    QImage latest() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return image_;
    }
    /// Timeline-linked mode: ask the decoder for the frame at `seconds` (source-media
    /// time) with play/pause state. The worker seeks only when the target jumps or runs
    /// backwards, then decodes forward to the requested timestamp.
    /// Unlink from a timeline (cable removed): drop the target and resume the local
    /// free-running decode loop instead of holding the last timeline frame.
    void setFreeRunning() {
        std::lock_guard<std::mutex> lock(targetMutex_);
        if (!hasTarget_) return;
        hasTarget_ = false;
        targetSerial_.fetch_add(1, std::memory_order_release);
    }
    QImage frameAt(double seconds, bool playing, uint64_t generation) {
        {
            std::lock_guard<std::mutex> lock(targetMutex_);
            if (!hasTarget_ || generation != targetGeneration_) {
                if (hasTarget_ && generation != targetGeneration_) hasTarget_ = false;
                targetSeconds_ = std::max(0.0, seconds);
                targetPlaying_ = playing;
                targetGeneration_ = generation;
                hasTarget_ = true;
                targetSerial_.fetch_add(1, std::memory_order_release);
            } else {
                targetSeconds_ = std::max(0.0, seconds);
                targetPlaying_ = playing;
                targetSerial_.fetch_add(1, std::memory_order_release);
            }
        }
        return latest();
    }

private:
    bool readTarget(double& target, bool& playing, uint64_t& generation, uint64_t& serial) {
        std::lock_guard<std::mutex> lock(targetMutex_);
        if (!hasTarget_) return false;
        target = targetSeconds_;
        playing = targetPlaying_;
        generation = targetGeneration_;
        serial = targetSerial_.load(std::memory_order_acquire);
        return true;
    }

    void sleepMs(int ms) {
        for (int i = 0; i < ms && !stop_.load(std::memory_order_acquire); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    void run() {
        AVFormatContext* format = nullptr;
        if (avformat_open_input(&format, path_.c_str(), nullptr, nullptr) != 0) return;
        if (avformat_find_stream_info(format, nullptr) < 0) {
            avformat_close_input(&format);
            return;
        }
        const int streamIndex =
            av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (streamIndex < 0) {
            avformat_close_input(&format);
            return;
        }
        AVStream* stream = format->streams[streamIndex];
        const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!codec) {
            avformat_close_input(&format);
            return;
        }
        AVCodecContext* context = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(context, stream->codecpar);
        context->thread_count = 1;
        if (avcodec_open2(context, codec, nullptr) < 0) {
            avcodec_free_context(&context);
            avformat_close_input(&format);
            return;
        }
        AVPacket* packet = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        SwsContext* sws = nullptr;
        int swsW = 0, swsH = 0, swsFmt = -1;
        std::vector<uint8_t> rgba;
        const AVRational tb = stream->time_base;
        const double tbSeconds = av_q2d(tb);
        // Presentation origin for target-time math. Use the stream start PTS when known
        // (mp4 usually 0, transport streams/MOV may not), otherwise the first decoded
        // frame. Using the first frame after a seek as the origin double-offsets every
        // target (e.g. a clip trimmed to 2.5..5.5s seeks to 2.5s, treats that frame as 0,
        // then looks for 2.5..5.5s *after* 2.5s = EOF → frozen picture).
        const bool haveStreamStart = stream->start_time != AV_NOPTS_VALUE;
        const double streamStart = haveStreamStart ? stream->start_time * tbSeconds : 0.0;
        double firstPts = haveStreamStart ? streamStart : -1.0;
        auto publish = [&](AVFrame* f, double relSeconds) {
            if (f->width <= 0 || f->height <= 0) return;
            if (!sws || swsW != f->width || swsH != f->height || swsFmt != f->format) {
                if (sws) sws_freeContext(sws);
                sws = sws_getContext(f->width, f->height,
                                     static_cast<AVPixelFormat>(f->format), f->width,
                                     f->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr,
                                     nullptr, nullptr);
                swsW = f->width;
                swsH = f->height;
                swsFmt = f->format;
            }
            if (!sws) return;
            rgba.resize(static_cast<size_t>(swsW) * swsH * 4);
            uint8_t* dst[4] = {rgba.data(), nullptr, nullptr, nullptr};
            int dstLinesize[4] = {swsW * 4, 0, 0, 0};
            sws_scale(sws, f->data, f->linesize, 0, swsH, dst, dstLinesize);
            QImage image(rgba.data(), swsW, swsH, swsW * 4, QImage::Format_RGBA8888);
            std::lock_guard<std::mutex> lock(mutex_);
            image_ = image.copy();
            imagePts_ = relSeconds;
            haveImage_ = true;
        };

        // Per-mode state. Free-running mode (no linked timeline) reproduces the original
        // wall-clock sequential loop; target mode follows the audio transport.
        auto clockStart = std::chrono::steady_clock::now();
        bool eof = false;
        bool targetMode = false;
        double currentPts = 0.0;
        bool haveDecoded = false;
        double lastTarget = -1000.0;
        uint64_t lastGeneration = 0;
        uint64_t lastSerial = 0;
        bool needSeek = false;

        while (!stop_.load(std::memory_order_acquire)) {
            double target = 0.0;
            bool playing = true;
            uint64_t generation = 0;
            uint64_t serial = 0;
            const bool hasTarget = readTarget(target, playing, generation, serial);
            if (hasTarget) {
                if (!targetMode) {
                    targetMode = true;
                    needSeek = true;
                }
                if (generation != lastGeneration) {
                    lastGeneration = generation;
                    needSeek = true;
                }
                const bool jump = needSeek || !haveDecoded ||
                                  target < currentPts - 0.20 ||
                                  target > currentPts + 0.75;
                if (jump) {
                    const double origin = haveStreamStart
                                              ? streamStart
                                              : (firstPts > 0.0 ? firstPts : 0.0);
                    const double fileTime = target + origin;
                    const int64_t ts = std::max<int64_t>(
                        0, static_cast<int64_t>(std::llround(fileTime / std::max(1e-9, tbSeconds))));
                    if (av_seek_frame(format, streamIndex, ts, AVSEEK_FLAG_BACKWARD) >= 0) {
                        avcodec_flush_buffers(context);
                        eof = false;
                    }
                    needSeek = false;
                    haveDecoded = false;
                    currentPts = target;
                }
                if (!playing && haveDecoded && std::fabs(currentPts - target) < 0.04) {
                    sleepMs(8);
                    continue;
                }
                bool decodedAny = false;
                bool reached = false;
                while (!stop_.load(std::memory_order_acquire) && !reached && !eof) {
                    const int read = av_read_frame(format, packet);
                    if (read == AVERROR_EOF || read < 0) {
                        eof = true;
                        break;
                    }
                    if (packet->stream_index != streamIndex) {
                        av_packet_unref(packet);
                        continue;
                    }
                    if (avcodec_send_packet(context, packet) == 0) {
                        while (avcodec_receive_frame(context, frame) == 0) {
                            const double pts =
                                (frame->best_effort_timestamp != AV_NOPTS_VALUE
                                     ? frame->best_effort_timestamp
                                     : (frame->pts != AV_NOPTS_VALUE ? frame->pts : 0)) *
                                tbSeconds;
                            if (firstPts < 0.0) firstPts = pts;
                            currentPts = std::max(0.0, pts - firstPts);
                            haveDecoded = true;
                            decodedAny = true;
                            publish(frame, currentPts);
                            av_frame_unref(frame);
                            if (currentPts >= target - 0.008) {
                                reached = true;
                                break;
                            }
                        }
                    }
                    av_packet_unref(packet);
                }
                // Pause when the transport is frozen on the requested frame.
                if (!playing && std::fabs(currentPts - target) < 0.04) {
                    sleepMs(8);
                } else if (!decodedAny) {
                    // EOF (EOF may have been hit before reaching target: hold last frame)
                    // or no target change: avoid a busy loop.
                    sleepMs(6);
                } else if (!reached) {
                    sleepMs(2);
                }
                (void)serial;
                (void)lastTarget;
                (void)lastSerial;
                continue;
            }

            // --- Free-running sequential playback (Node Editor preview / unlinked clip) ---
            if (targetMode) {
                // Transport disappeared (disconnect): return to free-running from now.
                targetMode = false;
                firstPts = haveStreamStart ? streamStart : -1.0;
                clockStart = std::chrono::steady_clock::now();
                if (av_seek_frame(format, streamIndex, 0, AVSEEK_FLAG_BACKWARD) >= 0) {
                    avcodec_flush_buffers(context);
                    eof = false;
                }
            }
            while (!eof && !stop_.load(std::memory_order_acquire)) {
                double t2 = 0.0; bool p2 = true; uint64_t g2 = 0, s2 = 0;
                if (readTarget(t2, p2, g2, s2)) break;
                const int read = av_read_frame(format, packet);
                if (read == AVERROR_EOF || read < 0) {
                    eof = true;
                    break;
                }
                if (packet->stream_index != streamIndex) {
                    av_packet_unref(packet);
                    continue;
                }
                if (avcodec_send_packet(context, packet) == 0) {
                    while (avcodec_receive_frame(context, frame) == 0) {
                        const double pts =
                            (frame->best_effort_timestamp != AV_NOPTS_VALUE
                                 ? frame->best_effort_timestamp
                                 : (frame->pts != AV_NOPTS_VALUE ? frame->pts : 0)) *
                            tbSeconds;
                        if (firstPts < 0.0) {
                            firstPts = pts;
                            clockStart = std::chrono::steady_clock::now();
                        }
                        const double targetSec = std::max(0.0, pts - firstPts);
                        for (;;) {
                            const double elapsed = std::chrono::duration<double>(
                                                       std::chrono::steady_clock::now() -
                                                       clockStart)
                                                       .count();
                            if (elapsed >= targetSec || stop_.load(std::memory_order_acquire))
                                break;
                            if (readTarget(t2, p2, g2, s2)) break;
                            std::this_thread::sleep_for(std::chrono::milliseconds(
                                static_cast<int>(std::min(10.0, (targetSec - elapsed) * 1000.0))));
                        }
                        publish(frame, targetSec);
                        av_frame_unref(frame);
                    }
                }
                av_packet_unref(packet);
            }
            if (stop_.load(std::memory_order_acquire)) break;
            if (eof) {
                if (av_seek_frame(format, streamIndex, 0, AVSEEK_FLAG_BACKWARD) < 0) {
                    sleepMs(100);
                } else {
                    avcodec_flush_buffers(context);
                }
                firstPts = haveStreamStart ? streamStart : -1.0;
                clockStart = std::chrono::steady_clock::now();
                eof = false;
                sleepMs(8);
            }
        }
        if (sws) sws_freeContext(sws);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&context);
        avformat_close_input(&format);
    }

    std::string path_;
    std::atomic<bool> stop_{false};
    std::thread worker_;
    mutable std::mutex mutex_;
    QImage image_;
    double imagePts_ = 0.0;
    bool haveImage_ = false;
    std::mutex targetMutex_;
    bool hasTarget_ = false;
    double targetSeconds_ = 0.0;
    bool targetPlaying_ = true;
    uint64_t targetGeneration_ = 0;
    std::atomic<uint64_t> targetSerial_{0};
};
#else
class NodeVideoFeed {
public:
    explicit NodeVideoFeed(std::string) {}
    QImage latest() const { return {}; }
    QImage frameAt(double, bool, uint64_t) { return {}; }
    void setFreeRunning() {}
};
#endif

/// One shared decoder per media asset: the live NodeGraphSource renderer and the Node
/// Editor preview pool both hold a shared_ptr to the same feed instead of decoding the
/// same file twice. The registry holds weak references so the decoder stops as soon as
/// the last consumer drops it.
std::mutex g_videoFeedRegistryMutex;
std::unordered_map<std::string, std::weak_ptr<NodeVideoFeed>> g_videoFeedRegistry;

std::shared_ptr<NodeVideoFeed> acquireNodeVideoFeed(const std::string& asset,
                                                   uint64_t transportKey = 0) {
    const std::string registryKey =
        transportKey != 0 ? asset + "|" + std::to_string(transportKey) : asset;
    std::lock_guard<std::mutex> lock(g_videoFeedRegistryMutex);
    const auto it = g_videoFeedRegistry.find(registryKey);
    if (it != g_videoFeedRegistry.end()) {
        if (auto live = it->second.lock()) return live;
    }
    auto feed = std::make_shared<NodeVideoFeed>(asset);
    g_videoFeedRegistry[registryKey] = feed;
    return feed;
}

QImage cachedPicture(const QString& path) {
    static std::mutex cacheMutex;
    static std::unordered_map<std::string, QImage> cache;
    if (path.isEmpty()) return QImage();
    const QFileInfo info(path);
    const std::string key = path.toStdString() + "|" +
                            std::to_string(info.size()) + "|" +
                            std::to_string(info.lastModified().toMSecsSinceEpoch());
    std::lock_guard<std::mutex> lock(cacheMutex);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    QImage image;
    if (!image.load(path)) image = QImage();
    if (cache.size() > 8) cache.clear();
    cache.emplace(key, image);
    return image;
}

/// A test card never changes until its size or options do, so it is painted once and
/// reused. Re-drawing it every frame would cost more than the animation it is measuring.
QImage testCardImage(int width, int height, const QColor& line, const QColor& background,
                     bool bars, bool grid, bool circles) {
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(background);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (bars) {
        static const char* kBarColors[] = {"#FFFFFF", "#FFFF00", "#00FFFF", "#00FF00",
                                           "#FF00FF", "#FF0000", "#0000FF"};
        const int barHeight = static_cast<int>(height * 0.62);
        const double barWidth = static_cast<double>(width) / 7.0;
        for (int i = 0; i < 7; ++i) {
            QColor color(kBarColors[i]);
            color.setAlphaF(0.88f);
            painter.fillRect(QRectF(i * barWidth, 0, barWidth + 1.0, barHeight), color);
        }
        // Grey steps under the bars, so contrast and banding are visible.
        for (int i = 0; i < 10; ++i) {
            const int level = static_cast<int>(255.0 * i / 9.0);
            painter.fillRect(QRectF(i * width / 10.0, barHeight, width / 10.0 + 1.0,
                                    height * 0.12),
                             QColor(level, level, level));
        }
    }

    QColor gridColor = line;
    gridColor.setAlphaF(0.35f);
    if (grid) {
        painter.setPen(QPen(gridColor, 1.0));
        for (int i = 1; i < 16; ++i) {
            const double x = width * i / 16.0;
            painter.drawLine(QPointF(x, 0), QPointF(x, height));
        }
        for (int i = 1; i < 9; ++i) {
            const double y = height * i / 9.0;
            painter.drawLine(QPointF(0, y), QPointF(width, y));
        }
    }

    if (circles) {
        QColor circleColor = line;
        circleColor.setAlphaF(0.75f);
        painter.setPen(QPen(circleColor, 1.5));
        painter.setBrush(Qt::NoBrush);
        const double minDim = std::min(width, height);
        for (int i = 1; i <= 5; ++i) {
            const double radius = minDim * 0.09 * i;
            painter.drawEllipse(QPointF(width * 0.5, height * 0.5), radius, radius);
        }
        painter.drawLine(QPointF(width * 0.5, 0), QPointF(width * 0.5, height));
        painter.drawLine(QPointF(0, height * 0.5), QPointF(width, height * 0.5));
    }

    QColor border = line;
    border.setAlphaF(0.85f);
    painter.setPen(QPen(border, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(1, 1, width - 2, height - 2));

    QFont label(QString::fromLatin1(rona::platform_sources::kDefaultUiFont));
    label.setPixelSize(std::max(10, height / 34));
    label.setBold(true);
    painter.setFont(label);
    painter.setPen(QColor("#FFFFFF"));
    painter.drawText(QRectF(16, height - height / 12.0 - 6, width - 32, height / 12.0),
                     Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("RONA \u00b7 TEST CARD"));
    painter.drawText(QRectF(16, height - height / 12.0 - 6, width - 32, height / 12.0),
                     Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("%1\u00d7%2").arg(width).arg(height));
    painter.end();
    return image;
}

/// Cached variant: same size and options -> same image.
QImage cachedTestCard(int width, int height, const QColor& line, const QColor& background,
                      bool bars, bool grid, bool circles) {
    static std::mutex cacheMutex;
    static std::unordered_map<std::string, QImage> cache;
    const std::string key = std::to_string(width) + "x" + std::to_string(height) + "/" +
                            std::to_string(line.rgba()) + "/" +
                            std::to_string(background.rgba()) + (bars ? "b" : "-") +
                            (grid ? "g" : "-") + (circles ? "c" : "-");
    std::lock_guard<std::mutex> lock(cacheMutex);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 8) cache.clear();
    QImage image = testCardImage(width, height, line, background, bars, grid, circles);
    cache[key] = image;
    return image;
}

struct ClipVectorTransform {
    float posXNorm = 0.0f;
    float posYNorm = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotationDeg = 0.0f;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
};

/// Cached modulator state used ONLY when the 48 kHz audio thread is inactive (e.g. a pure
/// visual graph with no `audio_output`), so `renderVisual()` never constructs sequencer
/// engines or parses JSON configs per frame.
struct VisualFallbackModulator {
    core::SequencerConfig baseSeqCfg{};
    core::DrumSequencerConfig drumSeqCfg{};
    core::EuclideanSequencerConfig eucCfg{};
    core::M185SequencerConfig m185Cfg{};
    core::BouncingBallsConfig ballsCfg{};
    std::unique_ptr<core::MidiSequencerEngine> sequencer;
    std::unique_ptr<core::DrumSequencerEngine> drumSequencer;
    std::unique_ptr<core::EuclideanSequencerEngine> euclideanSequencer;
    std::unique_ptr<core::M185SequencerEngine> m185Sequencer;
    std::unique_ptr<core::PumperEngine> pumper;
    std::unique_ptr<core::BouncingBallsEngine> bouncingBalls;
    nodes::FftAudioState fftAudio;
};

/// CPU drop shadow for the `drop_shadow` visual node (same math as the GPU clip effect).
/// The source alpha is shifted by the shadow offset, downsampled (the shadow is soft, so a
/// coarser buffer is invisible and keeps the Gaussian cheap on the CPU), blurred with a
/// separable Gaussian and composited behind the original pixels. `output` is premultiplied
/// ARGB32, matching the rest of the node renderer.
void renderDropShadowNode(const QImage& src, QImage& output, QImage& scratchH, QImage& scratchV,
                          float offsetX, float offsetY, float blurPx, float opacity,
                          float colorR, float colorG, float colorB) {
    const int w = src.width();
    const int h = src.height();
    if (output.width() != w || output.height() != h ||
        output.format() != QImage::Format_ARGB32_Premultiplied)
        output = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    if (w <= 0 || h <= 0) return;

    int factor = 1;
    if (blurPx >= 3.0f) factor = 2;
    if (blurPx >= 10.0f) factor = 4;
    if (blurPx >= 28.0f) factor = 6;
    const int lw = std::max(1, (w + factor - 1) / factor);
    const int lh = std::max(1, (h + factor - 1) / factor);
    auto prepare = [](QImage& img, int iw, int ih) {
        if (img.width() != iw || img.height() != ih ||
            img.format() != QImage::Format_Grayscale8)
            img = QImage(iw, ih, QImage::Format_Grayscale8);
    };
    prepare(scratchH, lw, lh);
    prepare(scratchV, lw, lh);

    // Bilinear source alpha at continuous pixel-centre coordinates (pixel i centre = i+0.5).
    auto sampleSourceAlpha = [&](float fx, float fy) -> float {
        const float px = fx - 0.5f;
        const float py = fy - 0.5f;
        const int x0 = static_cast<int>(std::floor(px));
        const int y0 = static_cast<int>(std::floor(py));
        const float tx = px - static_cast<float>(x0);
        const float ty = py - static_cast<float>(y0);
        auto at = [&](int ix, int iy) -> float {
            if (ix < 0 || ix >= w || iy < 0 || iy >= h) return 0.0f;
            const QRgb* row =
                reinterpret_cast<const QRgb*>(src.constScanLine(iy));
            return static_cast<float>(qAlpha(row[ix])) * (1.0f / 255.0f);
        };
        const float a0 = at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx;
        const float a1 = at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx;
        return a0 * (1.0f - ty) + a1 * ty;
    };

    // 1. Shift + downsample the source alpha into the shadow buffer.
    for (int ly = 0; ly < lh; ++ly) {
        uchar* row = scratchH.scanLine(ly);
        const float fy =
            (static_cast<float>(ly) + 0.5f) * static_cast<float>(factor) - offsetY;
        for (int lx = 0; lx < lw; ++lx) {
            const float fx =
                (static_cast<float>(lx) + 0.5f) * static_cast<float>(factor) - offsetX;
            const float a = clamp(sampleSourceAlpha(fx, fy), 0.0f, 1.0f);
            row[lx] = static_cast<uchar>(std::lround(a * 255.0f));
        }
    }

    // 2. Separable Gaussian blur: horizontal (scratchH -> scratchV) then vertical
    //    (scratchV -> scratchH).
    const float sigma = blurPx / (3.0f * static_cast<float>(factor));
    const int radius =
        blurPx > 0.01f ? std::max(1, static_cast<int>(std::ceil(sigma * 2.5f))) : 0;
    if (radius > 0) {
        std::vector<float> weights(static_cast<size_t>(2 * radius + 1));
        float weightSum = 0.0f;
        for (int i = -radius; i <= radius; ++i) {
            const float t = static_cast<float>(i) / sigma;
            const float wgt = std::exp(-0.5f * t * t);
            weights[static_cast<size_t>(i + radius)] = wgt;
            weightSum += wgt;
        }
        const float invSum = 1.0f / std::max(weightSum, 1.0e-6f);
        for (float& wgt : weights) wgt *= invSum;

        for (int y = 0; y < lh; ++y) {
            const uchar* in = scratchH.constScanLine(y);
            uchar* out = scratchV.scanLine(y);
            for (int x = 0; x < lw; ++x) {
                float sum = 0.0f;
                for (int k = -radius; k <= radius; ++k) {
                    const int sx = std::clamp(x + k, 0, lw - 1);
                    sum += weights[static_cast<size_t>(k + radius)] *
                           static_cast<float>(in[sx]);
                }
                out[x] = static_cast<uchar>(std::lround(clamp(sum, 0.0f, 255.0f)));
            }
        }
        std::vector<float> rowAcc(static_cast<size_t>(lw));
        for (int y = 0; y < lh; ++y) {
            std::fill(rowAcc.begin(), rowAcc.end(), 0.0f);
            for (int k = -radius; k <= radius; ++k) {
                const int sy = std::clamp(y + k, 0, lh - 1);
                const uchar* in = scratchV.constScanLine(sy);
                const float wgt = weights[static_cast<size_t>(k + radius)];
                for (int x = 0; x < lw; ++x)
                    rowAcc[static_cast<size_t>(x)] += wgt * static_cast<float>(in[x]);
            }
            uchar* out = scratchH.scanLine(y);
            for (int x = 0; x < lw; ++x)
                out[x] = static_cast<uchar>(
                    std::lround(clamp(rowAcc[static_cast<size_t>(x)], 0.0f, 255.0f)));
        }
    }

    // 3. Composite the tinted shadow behind the source.
    auto sampleShadow = [&](float fx, float fy) -> float {
        const float px = fx - 0.5f;
        const float py = fy - 0.5f;
        const int x0 = static_cast<int>(std::floor(px));
        const int y0 = static_cast<int>(std::floor(py));
        const float tx = px - static_cast<float>(x0);
        const float ty = py - static_cast<float>(y0);
        auto at = [&](int ix, int iy) -> float {
            ix = std::clamp(ix, 0, lw - 1);
            iy = std::clamp(iy, 0, lh - 1);
            return static_cast<float>(scratchH.constScanLine(iy)[ix]) * (1.0f / 255.0f);
        };
        const float a0 = at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx;
        const float a1 = at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx;
        return a0 * (1.0f - ty) + a1 * ty;
    };

    const float invFactor = 1.0f / static_cast<float>(factor);
    const float r255 = clamp(colorR, 0.0f, 1.0f) * 255.0f;
    const float g255 = clamp(colorG, 0.0f, 1.0f) * 255.0f;
    const float b255 = clamp(colorB, 0.0f, 1.0f) * 255.0f;
    for (int y = 0; y < h; ++y) {
        const QRgb* in = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        QRgb* out = reinterpret_cast<QRgb*>(output.scanLine(y));
        const float fy = (static_cast<float>(y) + 0.5f) * invFactor;
        for (int x = 0; x < w; ++x) {
            const float a = static_cast<float>(qAlpha(in[x])) * (1.0f / 255.0f);
            const float shA =
                sampleShadow((static_cast<float>(x) + 0.5f) * invFactor, fy) * opacity;
            const float add = shA * (1.0f - a);
            const float oa = a + add;
            if (oa <= 0.0001f) {
                out[x] = 0;
                continue;
            }
            const int r =
                static_cast<int>(std::lround(static_cast<float>(qRed(in[x])) + r255 * add));
            const int g =
                static_cast<int>(std::lround(static_cast<float>(qGreen(in[x])) + g255 * add));
            const int b =
                static_cast<int>(std::lround(static_cast<float>(qBlue(in[x])) + b255 * add));
            const int alpha = std::clamp(
                static_cast<int>(std::lround(oa * 255.0f)), 0, 255);
            out[x] = qRgba(std::clamp(std::min(r, alpha), 0, 255),
                           std::clamp(std::min(g, alpha), 0, 255),
                           std::clamp(std::min(b, alpha), 0, 255), alpha);
        }
    }
}

/// One precompiled visual evaluation step. Built once per `graphVersion`/size/preview mode
/// so the per-frame loop never re-resolves node specs, bypass flags, input maps or static
/// cache eligibility.
struct VisualPlanStep {
    size_t index = 0;
    const NodeTypeSpec* spec = nullptr;
    const std::unordered_map<std::string, size_t>* inputs = nullptr;
    uint8_t bypassed = 0;
    uint8_t skip = 0;
    uint8_t cacheable = 0;
};

struct SpectrumNodeState {
    uint32_t nodeId = 0;
    int bandCount = 0;
    std::array<float, 96> levels{};
    std::array<float, 96> peaks{};
    float outputValue = 0.0f;
    double lastTime = -1.0;
};

/// Cached CPU results of the expensive generative-geometry nodes, keyed by a content
/// signature (node id/type + evaluated params + upstream signature). Survives frame pool
/// resets so voxelization/space colonization/SDF meshing only recompute when an input or
/// parameter changes instead of every 60 Hz frame.
struct GenerativeNodeCacheEntry {
    uint64_t signature = 0;
    std::shared_ptr<const rona::generative::VoxelGrid> voxels;
    std::shared_ptr<const rona::generative::PointCloud> points;
    std::shared_ptr<const rona::generative::BranchSkeleton> branches;
    std::shared_ptr<const rona::generative::SdfField> sdf;
    std::shared_ptr<const rona::generative::TriangleMesh> generatedMesh;
    std::shared_ptr<const rona::engine3d::CustomMesh> renderMesh;
};

struct Visual3DNodeState {
    bool meshValid = false;
    rona::engine3d::MeshDesc mesh{};
    bool materialValid = false;
    rona::engine3d::MaterialDesc material{};
    bool geometryValid = false;
    rona::engine3d::GeometryDesc geometry{};
    bool instancesValid = false;
    std::vector<rona::engine3d::GeometryDesc> instances;
    const QImage* texture = nullptr;
    const QImage* mrTexture = nullptr;
    const QImage* normalTexture = nullptr;
    const QImage* occlusionTexture = nullptr;
    const QImage* emissiveTexture = nullptr;
    bool cameraValid = false;
    rona::engine3d::CameraDesc camera{};
    bool lightValid = false;
    rona::engine3d::LightDesc light{};
    // Generative geometry intermediates carried between the new 3D modules.
    std::shared_ptr<const rona::generative::VoxelGrid> voxels;
    std::shared_ptr<const rona::generative::PointCloud> points;
    std::shared_ptr<const rona::generative::BranchSkeleton> branches;
    std::shared_ptr<const rona::generative::SdfField> sdf;
    std::shared_ptr<const rona::generative::TriangleMesh> generatedMesh;
    uint64_t genSignature = 0;
};

uint64_t genHashMix(uint64_t h, uint64_t value) {
    h ^= value + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

uint64_t genHashFloat(uint64_t h, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return genHashMix(h, bits);
}

uint64_t genHashString(uint64_t h, const std::string& text) {
    h = genHashMix(h, text.size());
    for (unsigned char c : text) h = genHashMix(h, c);
    return h;
}

std::shared_ptr<rona::engine3d::CustomMesh> makeRenderMesh(
    const rona::generative::TriangleMesh& mesh) {
    static std::atomic<uint64_t> nextRevision{1};
    auto out = std::make_shared<rona::engine3d::CustomMesh>();
    out->vertices.resize(mesh.positions.size());
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        rona::engine3d::MeshVertex& v = out->vertices[i];
        v.x = mesh.positions[i].x;
        v.y = mesh.positions[i].y;
        v.z = mesh.positions[i].z;
        if (i < mesh.normals.size()) {
            v.nx = mesh.normals[i].x;
            v.ny = mesh.normals[i].y;
            v.nz = mesh.normals[i].z;
        }
        if (i < mesh.uvs.size()) {
            v.u = mesh.uvs[i].x;
            v.v = mesh.uvs[i].y;
        }
        v.ao = i < mesh.ao.size() ? mesh.ao[i] : 1.0f;
    }
    out->indices = mesh.indices;
    out->revision = nextRevision.fetch_add(1, std::memory_order_relaxed);
    return out;
}

rona::generative::TriangleMesh triangleMeshFromRender(
    const rona::engine3d::CustomMesh& source, float sourceSize) {
    rona::generative::TriangleMesh out;
    out.sourceSize = sourceSize;
    out.positions.resize(source.vertices.size());
    out.normals.resize(source.vertices.size());
    out.uvs.resize(source.vertices.size());
    out.ao.assign(source.vertices.size(), 1.0f);
    for (size_t i = 0; i < source.vertices.size(); ++i) {
        const rona::engine3d::MeshVertex& v = source.vertices[i];
        out.positions[i] = {v.x, v.y, v.z};
        out.normals[i] = {v.nx, v.ny, v.nz};
        out.uvs[i] = {v.u, v.v};
    }
    out.indices = source.indices;
    return out;
}

/// Fills a MeshDesc custom mesh from a generated TriangleMesh, preserving the upstream
/// size multiplier so geo3d renders it at the same world scale as the base geometry.
void applyGeneratedMesh(rona::engine3d::MeshDesc& desc,
                        const std::shared_ptr<const rona::engine3d::CustomMesh>& renderMesh,
                        float sourceSize) {
    desc = rona::engine3d::MeshDesc{};
    desc.shape = rona::engine3d::MeshShape::Custom;
    desc.size = sourceSize > 0.001f ? sourceSize : 1.0f;
    desc.customMesh = renderMesh;
}

/// Persistent frame-buffer and plan pool owned by the OBS video thread on `NodeGraphSource`.
/// Keeps `QImage` reference counts strictly at 1 via raw `const QImage*` output pointers,
/// eliminating ~1.3–2.0 GB/s of full-HD `QImage` allocation/page-fault churn at 60 FPS.
struct VisualRenderPool {
    uint64_t clipId = 0; ///< non-zero for live NodeGraphSource clips (timeline transport lookup)
    uint64_t planVersion = 0;
    int poolWidth = 0;
    int poolHeight = 0;
    uint8_t planPreviewAll = 0xFF;

    QImage emptyImage;
    std::vector<const NodeTypeSpec*> nodeSpecs;
    std::vector<uint8_t> skipVisualNode;
    std::vector<uint8_t> nodeCacheable;
    std::vector<uint8_t> nodeCacheValid;
    std::vector<uint8_t> nodeCacheExternal;
    std::vector<VisualPlanStep> planSteps;
    std::vector<VisualFallbackModulator> fallbackMods;

    std::vector<QImage> slotImages;
    std::vector<QImage> externalImages;
    std::vector<QImage> subGrids;
    QImage clipTransformImage;
    /// Scratch buffers for the CPU `drop_shadow` node (shared low-res alpha + blur passes).
    QImage shadowScratchA;
    QImage shadowScratchB;
    std::vector<const QImage*> nodeOutputs;
    std::vector<float> floatOutputs;
    std::vector<uint8_t> hasFloatOutput;
    std::vector<QPointF> pointScratch;
    std::vector<ParticleState> particleStates;
    std::vector<ParticleLifeSim> particleLifeStates;
    std::vector<Visual3DNodeState> threeD;
    std::vector<GenerativeNodeCacheEntry> generativeCache;
    std::vector<SpectrumNodeState> spectrumStates;
    std::unordered_map<std::string, std::shared_ptr<NodeVideoFeed>> videoFeeds;
    uint8_t pureVectorFinal = 0;
};

void prepareVisualPlan(const CompiledGraph& compiled, uint64_t graphVersion, int width,
                       int height, VisualRenderPool& pool, bool previewAll = false) {
    const NodeGraph& graph = compiled.graph;
    const size_t n = graph.nodes.size();
    const uint8_t previewBit = previewAll ? 1 : 0;

    bool invalidate = false;
    if (pool.poolWidth != width || pool.poolHeight != height) {
        pool.poolWidth = width;
        pool.poolHeight = height;
        pool.emptyImage = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        pool.emptyImage.fill(Qt::transparent);
        pool.slotImages.clear();
        pool.externalImages.clear();
        invalidate = true;
    }
    if (pool.slotImages.size() != n) {
        pool.slotImages.resize(n);
        invalidate = true;
    }
    if (pool.externalImages.size() != n) {
        pool.externalImages.resize(n);
        invalidate = true;
    }
    if (pool.subGrids.size() != n) pool.subGrids.resize(n);
    pool.nodeOutputs.assign(n, nullptr);
    pool.floatOutputs.assign(n, 0.0f);
    pool.hasFloatOutput.assign(n, 0);
    if (pool.particleStates.size() != n) pool.particleStates.resize(n);
    if (pool.particleLifeStates.size() != n) pool.particleLifeStates.resize(n);
    for (ParticleState& st : pool.particleStates) {
        st.valid = false;
        st.hasCamera = false;
        st.points.clear();
        st.camera = OrbitCameraState{};
    }
    if (pool.threeD.size() != n) pool.threeD.resize(n);
    for (Visual3DNodeState& st : pool.threeD) st = Visual3DNodeState{};
    if (pool.generativeCache.size() != n) pool.generativeCache.resize(n);
    if (pool.spectrumStates.size() != n) pool.spectrumStates.resize(n);

    if (pool.planVersion != graphVersion || pool.nodeSpecs.size() != n ||
        pool.planPreviewAll != previewBit) {
        invalidate = true;
    }
    if (invalidate) {
        pool.nodeCacheValid.assign(n, 0);
        pool.nodeCacheExternal.assign(n, 0);
    }
    if (!invalidate) return;

    pool.planVersion = graphVersion;
    pool.planPreviewAll = previewBit;
    // Drop decoder feeds for media assets no longer referenced by this graph.
    if (!pool.videoFeeds.empty()) {
        std::unordered_set<std::string> usedAssets;
        for (const core::NodeGraphNode& node : graph.nodes) {
            if (node.type != "media.video" && node.type != "media_clip") continue;
            const QString asset = nodeVideoAssetPath(node);
            if (!asset.isEmpty()) usedAssets.insert(asset.toStdString());
        }
        for (auto it = pool.videoFeeds.begin(); it != pool.videoFeeds.end();) {
            if (usedAssets.count(it->first) == 0)
                it = pool.videoFeeds.erase(it);
            else
                ++it;
        }
    }
    pool.nodeSpecs.assign(n, nullptr);
    pool.skipVisualNode.assign(n, 0);
    pool.nodeCacheable.assign(n, 0);
    pool.planSteps.clear();
    pool.fallbackMods.clear();
    pool.fallbackMods.resize(n);

    int rootVisualIdx = -1;
    int lastVisualIdx = -1;
    for (size_t idx : compiled.order) {
        if (idx >= n) continue;
        const core::NodeGraphNode& node = graph.nodes[idx];
        if (node.type == "frame") continue;
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        pool.nodeSpecs[idx] = spec;
        if (!spec) continue;

        if (spec->domain == core::NodeDomain::Visual) {
            if (!core::compiledNodeBypassed(compiled, idx))
                lastVisualIdx = static_cast<int>(idx);
            if (node.type == "output") rootVisualIdx = static_cast<int>(idx);
        } else if (spec->domain == core::NodeDomain::Audio) {
            VisualFallbackModulator& fm = pool.fallbackMods[idx];
            if (node.type == "sequencer") {
                fm.baseSeqCfg = core::sequencerConfigFromJson(node.params);
                fm.sequencer = std::make_unique<core::MidiSequencerEngine>();
                fm.sequencer->configure(fm.baseSeqCfg);
            } else if (node.type == "drum_sequencer") {
                fm.drumSeqCfg = core::drumSequencerConfigFromJson(node.params, node.data);
                fm.drumSequencer = std::make_unique<core::DrumSequencerEngine>();
                fm.drumSequencer->configure(fm.drumSeqCfg);
            } else if (node.type == "euclidean_sequencer") {
                fm.eucCfg = core::euclideanSequencerConfigFromJson(node.params);
                fm.euclideanSequencer = std::make_unique<core::EuclideanSequencerEngine>();
                fm.euclideanSequencer->configure(fm.eucCfg);
            } else if (node.type == "m185_sequencer") {
                fm.m185Cfg = core::m185SequencerConfigFromJson(node.params, node.data);
                fm.m185Sequencer = std::make_unique<core::M185SequencerEngine>();
                fm.m185Sequencer->configure(fm.m185Cfg);
            } else if (node.type == "pumper") {
                fm.pumper = std::make_unique<core::PumperEngine>();
                fm.pumper->configure(core::pumperConfigFromJson(node.params));
            } else if (node.type == "bouncing_balls") {
                fm.ballsCfg = core::bouncingBallsConfigFromJson(node.params);
                fm.bouncingBalls = std::make_unique<core::BouncingBallsEngine>();
                fm.bouncingBalls->configure(fm.ballsCfg);
            }
        }
    }

    const int finalIdx = (rootVisualIdx >= 0) ? rootVisualIdx : lastVisualIdx;
    pool.pureVectorFinal = 0;
    if (finalIdx < 0) return;

    // Detect a graph whose final image is rendered directly from vectors (shape / pattern,
    // optionally through one transform node) so the clip transform can stay crisp in vector
    // space instead of resampling a finished bitmap.
    if (!previewAll && !core::compiledNodeBypassed(compiled, static_cast<size_t>(finalIdx))) {
        size_t producer = static_cast<size_t>(finalIdx);
        for (int guard = 0; guard < 8; ++guard) {
            if (graph.nodes[producer].type != "output") break;
            const auto inIt = compiled.inputs.find(producer);
            if (inIt == compiled.inputs.end()) break;
            const auto cableIt = inIt->second.find("in");
            if (cableIt == inIt->second.end() || cableIt->second >= n) break;
            producer = cableIt->second;
        }
        const std::string& producerType = graph.nodes[producer].type;
        bool pureVector = producerType == "shape" || producerType == "pattern";
        if (!pureVector && producerType == "transform") {
            const auto inIt = compiled.inputs.find(producer);
            if (inIt != compiled.inputs.end()) {
                const auto cableIt = inIt->second.find("in");
                if (cableIt != inIt->second.end() && cableIt->second < n) {
                    const std::string& srcType = graph.nodes[cableIt->second].type;
                    if (srcType == "shape" || srcType == "pattern") pureVector = true;
                }
            }
        }
        pool.pureVectorFinal = pureVector ? 1 : 0;
    }

    // 1. Mark only visual nodes reachable from `finalIdx` so disconnected visual branches cost 0 ms.
    //    Preview rendering keeps every visual node so each editor card can show its own output.
    std::vector<uint8_t> reachable(n, previewAll ? 1 : 0);
    if (!previewAll) {
        std::vector<size_t> stack;
        stack.push_back(static_cast<size_t>(finalIdx));
        reachable[static_cast<size_t>(finalIdx)] = 1;
        while (!stack.empty()) {
            const size_t cur = stack.back();
            stack.pop_back();
            const auto inIt = compiled.inputs.find(cur);
            if (inIt == compiled.inputs.end()) continue;
            for (const auto& kv : inIt->second) {
                const size_t src = kv.second;
                if (src < n && !reachable[src]) {
                    reachable[src] = 1;
                    stack.push_back(src);
                }
            }
        }
    }

    for (size_t idx = 0; idx < n; ++idx) {
        const NodeTypeSpec* spec = pool.nodeSpecs[idx];
        if (!spec || spec->domain != core::NodeDomain::Visual) continue;
        if (!reachable[idx]) {
            pool.skipVisualNode[idx] = 1;
        }
    }

    // 2. Skip intermediate full-frame bitmap rasterization for vector `shape` / `pattern` nodes
    // whose output ONLY feeds `transform` on port `"in"` (`transform` folds them directly in vector space).
    if (!previewAll) {
        for (size_t idx = 0; idx < n; ++idx) {
            if (pool.skipVisualNode[idx] || static_cast<int>(idx) == finalIdx) continue;
            const std::string& t = graph.nodes[idx].type;
            if (t != "shape" && t != "pattern") continue;

            int visualConsumers = 0;
            bool allTransformIn = true;
            for (size_t dst = 0; dst < n; ++dst) {
                if (!reachable[dst] || pool.skipVisualNode[dst]) continue;
                const NodeTypeSpec* dstSpec = pool.nodeSpecs[dst];
                if (!dstSpec || dstSpec->domain != core::NodeDomain::Visual) continue;
                const auto inIt = compiled.inputs.find(dst);
                if (inIt == compiled.inputs.end()) continue;
                for (const auto& kv : inIt->second) {
                    if (kv.second != idx) continue;
                    ++visualConsumers;
                    if (graph.nodes[dst].type != "transform" || kv.first != "in") {
                        allTransformIn = false;
                    }
                }
            }
            if (visualConsumers > 0 && allTransformIn) {
                pool.skipVisualNode[idx] = 1;
            }
        }
    }

    // 3. Propagate temporal dependency through every cable (including float modulation
    //    cables from audio-domain nodes) and precompile the visual step list. A static
    //    generator/effect whose inputs are all static becomes cacheable for this plan.
    std::vector<uint8_t> dynamic(n, 0);
    for (size_t idx : compiled.order) {
        if (idx >= n) continue;
        const core::NodeGraphNode& node = graph.nodes[idx];
        const NodeTypeSpec* spec = pool.nodeSpecs[idx];
        bool dep = core::nodeIsDirectlyTimeDependent(node);
        if (spec && spec->domain == core::NodeDomain::Audio) dep = true;
        if (node.type == "mesh_primitive" || node.type == "gltf_mesh" ||
            node.type == "material3d" || node.type == "geo3d" ||
            node.type == "geo_instancer3d" || node.type == "camera3d" ||
            node.type == "light3d" || node.type == "render3d" || node.type == "voxelize" ||
            node.type == "voxel_points" || node.type == "space_colonization" ||
            node.type == "branch_sdf" || node.type == "sdf_mesh" || node.type == "mesh_ao")
            dep = true;
        const auto inIt = compiled.inputs.find(idx);
        if (inIt != compiled.inputs.end()) {
            for (const auto& kv : inIt->second) {
                if (kv.second < n && dynamic[kv.second]) {
                    dep = true;
                    break;
                }
            }
        }
        dynamic[idx] = dep ? 1 : 0;
        const bool bypassed = core::compiledNodeBypassed(compiled, idx);
        pool.nodeCacheable[idx] =
            (spec && spec->domain == core::NodeDomain::Visual && !dep && !bypassed &&
             !pool.skipVisualNode[idx] && node.type != "output" && node.type != "frame")
                ? 1
                : 0;
    }

    pool.planSteps.reserve(compiled.order.size());
    for (size_t idx : compiled.order) {
        if (idx >= n) continue;
        const core::NodeGraphNode& node = graph.nodes[idx];
        if (node.type == "frame") continue;
        VisualPlanStep step;
        step.index = idx;
        step.spec = pool.nodeSpecs[idx];
        step.bypassed = core::compiledNodeBypassed(compiled, idx) ? 1 : 0;
        step.skip = pool.skipVisualNode[idx];
        step.cacheable = pool.nodeCacheable[idx];
        const auto inIt = compiled.inputs.find(idx);
        step.inputs = inIt != compiled.inputs.end() ? &inIt->second : nullptr;
        pool.planSteps.push_back(step);
    }
}

struct SpectrumColorStop {
    float pos = 0.0f;
    QColor color;
};

QColor spectrumLerpColor(const QColor& a, const QColor& b, float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    return QColor(static_cast<int>(std::lround(a.red() + (b.red() - a.red()) * u)),
                  static_cast<int>(std::lround(a.green() + (b.green() - a.green()) * u)),
                  static_cast<int>(std::lround(a.blue() + (b.blue() - a.blue()) * u)),
                  static_cast<int>(std::lround(a.alpha() + (b.alpha() - a.alpha()) * u)));
}

int buildSpectrumStops(const QString& gradient, const QColor& customA, const QColor& customB,
                       std::array<SpectrumColorStop, 8>& stops) {
    auto set = [&](std::initializer_list<SpectrumColorStop> list) {
        int count = 0;
        for (const SpectrumColorStop& stop : list) {
            if (count < static_cast<int>(stops.size())) stops[static_cast<size_t>(count++)] = stop;
        }
        return count;
    };
    if (gradient == QStringLiteral("custom"))
        return set({{0.0f, customA}, {1.0f, customB}});
    if (gradient == QStringLiteral("classic"))
        return set({{0.0f, QColor("#FF3B30")}, {0.22f, QColor("#FF9F0A")},
                    {0.45f, QColor("#FFE66B")}, {0.68f, QColor("#30D158")},
                    {0.86f, QColor("#5CE1FF")}, {1.0f, QColor("#FFFFFF")}});
    if (gradient == QStringLiteral("orangered"))
        return set({{0.0f, QColor("#7A0B0B")}, {0.30f, QColor("#FF3B30")},
                    {0.58f, QColor("#FF9F0A")}, {0.82f, QColor("#FFD23D")},
                    {1.0f, QColor("#FFF6D5")}});
    if (gradient == QStringLiteral("rainbow"))
        return set({{0.0f, QColor("#FF3B30")}, {0.17f, QColor("#FF9F0A")},
                    {0.34f, QColor("#FFE66B")}, {0.50f, QColor("#30D158")},
                    {0.67f, QColor("#00C7FF")}, {0.83f, QColor("#5E5CE6")},
                    {1.0f, QColor("#BF5AF2")}});
    if (gradient == QStringLiteral("steelblue"))
        return set({{0.0f, QColor("#0B1E33")}, {0.30f, QColor("#2E5C8A")},
                    {0.60f, QColor("#6EA8FF")}, {0.84f, QColor("#BFE4FF")},
                    {1.0f, QColor("#FFFFFF")}});
    // "prism" (default): audioMotion-like pink -> violet -> cyan -> mint -> cream.
    return set({{0.0f, QColor("#FF2E93")}, {0.24f, QColor("#B18CFF")},
                {0.48f, QColor("#5CE1FF")}, {0.72f, QColor("#80FFD2")},
                {1.0f, QColor("#FFF6A8")}});
}

QColor spectrumColorAt(const std::array<SpectrumColorStop, 8>& stops, int count, float t) {
    if (count <= 0) return QColor("#80FFD2");
    const float u = std::clamp(t, 0.0f, 1.0f);
    if (u <= stops[0].pos) return stops[0].color;
    for (int i = 1; i < count; ++i) {
        if (u <= stops[static_cast<size_t>(i)].pos) {
            const SpectrumColorStop& a = stops[static_cast<size_t>(i - 1)];
            const SpectrumColorStop& b = stops[static_cast<size_t>(i)];
            const float span = std::max(1e-5f, b.pos - a.pos);
            return spectrumLerpColor(a.color, b.color, (u - a.pos) / span);
        }
    }
    return stops[static_cast<size_t>(count - 1)].color;
}

float averageSpectrumBandDb(const std::array<float, media::SpectrumTap::kBandCount>& raw,
                            float f0, float f1) {
    constexpr float kMin = media::SpectrumTap::kMinHz;
    constexpr float kMax = media::SpectrumTap::kMaxHz;
    constexpr int kCount = media::SpectrumTap::kBandCount;
    const float logSpan = std::log(kMax / kMin);
    auto indexFor = [&](float hz) {
        const float clamped = std::clamp(hz, kMin, kMax);
        return std::clamp(std::log(clamped / kMin) / logSpan * kCount, 0.0f,
                          static_cast<float>(kCount - 1));
    };
    const float a = indexFor(std::min(f0, f1));
    const float b = indexFor(std::max(f0, f1));
    const int first = std::clamp(static_cast<int>(std::floor(a)), 0, kCount - 1);
    const int last = std::clamp(static_cast<int>(std::ceil(b)), first, kCount - 1);
    double power = 0.0;
    int n = 0;
    for (int k = first; k <= last; ++k) {
        power += std::pow(10.0, static_cast<double>(raw[static_cast<size_t>(k)]) / 10.0);
        ++n;
    }
    if (n <= 0) return -120.0f;
    return static_cast<float>(std::clamp(10.0 * std::log10(std::max(power / n, 1e-12)),
                                         -120.0, 0.0));
}

// --- Pop-art / comic visual generators + print-processor (Batch 1) ---------------------
struct PopPatternStyle {
    QString mode;
    QColor colorA;
    QColor colorB;
    QColor colorC;
    QColor ink;
    QColor background;
    double density = 18.0;
    double speed = 0.25;
    double angle = 0.0;
    double warp = 0.35;
    double seed = 7.0;
    double backdrop = 1.0;
};

double popHash01(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<double>(h & 0xFFFFFFu) / 16777215.0;
}

void paintPopPattern(QPainter& painter, int width, int height, double time,
                     const PopPatternStyle& s) {
    if (width <= 0 || height <= 0) return;
    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double minDim = std::min(w, h);
    const double t = time * s.speed;
    const double angleRad = s.angle * 3.14159265358979 / 180.0;
    const double tau = 6.28318530717958;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QColor bg = s.background;
    bg.setAlphaF(bg.alphaF() * std::clamp(s.backdrop, 0.0, 1.0));
    if (bg.alphaF() > 0.001) painter.fillRect(QRectF(0, 0, w, h), bg);

    if (s.mode == QStringLiteral("seigaiha_waves")) {
        const double cols = std::clamp(std::round(s.density), 4.0, 36.0);
        const double cell = w / cols;
        const double rowStep = cell * 0.5;
        const double scroll = std::fmod(t * cell * 0.75, cell * 2.0);
        const int rows = static_cast<int>(std::ceil((h + cell * 4.0) / rowStep)) + 2;
        const int colStart = -2;
        const int colEnd = static_cast<int>(std::ceil(w / cell)) + 2;
        for (int row = -3; row < rows; ++row) {
            const double y = row * rowStep + scroll;
            const double drift =
                ((row & 1) ? cell * 0.5 : 0.0) +
                std::sin(t * 0.6 + row * 0.73 + s.seed) * s.warp * cell * 0.16;
            for (int col = colStart; col <= colEnd; ++col) {
                const double cx = col * cell + drift + cell * 0.5;
                const double cy = y;
                const QColor base = ((row & 1) == 0) ? s.colorA : s.colorB;
                painter.setPen(Qt::NoPen);
                painter.setBrush(base);
                painter.drawEllipse(QPointF(cx, cy), cell * 0.64, cell * 0.64);
                for (int k = 0; k < 4; ++k) {
                    const double rr = cell * (0.57 - k * 0.125);
                    const QColor arcColor =
                        (k == 0) ? s.ink : ((k & 1) ? s.colorC : s.background.lighter(150));
                    QPen pen(arcColor, std::max(1.0, cell * (k == 0 ? 0.040 : 0.055)));
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);
                    painter.drawArc(QRectF(cx - rr, cy - rr, 2.0 * rr, 2.0 * rr), 0, 180 * 16);
                }
            }
        }
    } else if (s.mode == QStringLiteral("hazard_stripes")) {
        const double stripeW = std::max(14.0, minDim / std::max(4.0, s.density * 0.55));
        const double span = std::hypot(w, h) * 1.25;
        const double scroll = std::fmod(t * stripeW * 1.6, stripeW * 2.0);
        painter.save();
        painter.translate(w * 0.5, h * 0.5);
        painter.rotate(s.angle + t * 10.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(s.ink);
        for (double x = -span - scroll; x < span; x += stripeW * 2.0) {
            painter.drawRect(QRectF(x, -span, stripeW, span * 2.0));
        }
        painter.restore();

        // Offset magenta/blue halftone splat zones + hard comic shards.
        const double spacing = std::max(6.0, minDim / 44.0);
        const QPointF splat(w * (0.68 + 0.05 * std::sin(t * 0.8 + s.seed)),
                            h * (0.34 + 0.05 * std::cos(t * 0.6 + s.seed * 0.7)));
        const double splatR = minDim * (0.22 + 0.08 * s.warp);
        QPainterPath dotsA;
        QPainterPath dotsB;
        const QPointF splat2(w * 0.24, h * 0.76);
        for (double y = spacing * 0.5; y < h; y += spacing) {
            const double rowOff = (static_cast<int>(std::round(y / spacing)) & 1) ? spacing * 0.5 : 0.0;
            for (double x = spacing * 0.5; x < w + spacing; x += spacing) {
                const QPointF p(x + rowOff, y);
                const double d1 = std::hypot(p.x() - splat.x(), p.y() - splat.y()) / splatR;
                if (d1 < 1.0) {
                    const double rr = spacing * (0.20 + 0.26 * s.warp) * (0.55 + 0.45 * (1.0 - d1));
                    if (rr > 0.4) dotsA.addEllipse(p, rr, rr);
                }
                const double d2 = std::hypot(p.x() - splat2.x(), p.y() - splat2.y()) /
                                  (minDim * 0.18);
                if (d2 < 1.0) {
                    const double rr = spacing * 0.18 * (0.5 + 0.5 * (1.0 - d2));
                    if (rr > 0.4) dotsB.addEllipse(p, rr, rr);
                }
            }
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(s.colorB);
        painter.drawPath(dotsA);
        painter.setBrush(s.colorC);
        painter.drawPath(dotsB);

        auto shard = [&](double ux, double uy, double su, double sv) {
            const QPointF c(ux * w, uy * h);
            const double pulse = 0.9 + 0.1 * std::sin(t * 2.4 + ux * 9.0);
            QPainterPath p;
            p.moveTo(c.x(), c.y() - sv * h * 0.5 * pulse);
            p.lineTo(c.x() + su * w * 0.5, c.y());
            p.lineTo(c.x(), c.y() + sv * h * 0.5 * pulse);
            p.closeSubpath();
            return p;
        };
        painter.setBrush(s.ink);
        const double shift = std::sin(t * 1.4) * minDim * 0.02;
        painter.drawPath(shard(0.86 + shift / w, 0.16, 0.12, 0.26));
        painter.drawPath(shard(0.10, 0.92, 0.10, 0.22));
        painter.setBrush(s.colorC);
        painter.drawPath(shard(0.90, 0.72, 0.08, 0.20));
        painter.setBrush(QColor(255, 255, 255, 235));
        painter.drawPath(shard(0.72, 0.20, 0.16, 0.05));
        painter.drawPath(shard(0.18, 0.30, 0.20, 0.045));
    } else if (s.mode == QStringLiteral("radial_city_bokeh")) {
        const QPointF center(w * 0.5, h * 0.53);
        const double breathe = 1.0 + 0.025 * std::sin(t * 2.2);
        const int towers = std::clamp(static_cast<int>(std::lround(s.density)), 6, 24);
        const double rot = angleRad + t * 0.12;
        const QColor palette[4] = {s.colorA, s.colorB, s.colorC, s.ink};
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < towers; ++i) {
                if ((i & 1) != pass) continue;
                const double a = rot + tau * static_cast<double>(i) / towers;
                const double ca = std::cos(a), sa = std::sin(a);
                const bool big = (i & 1) == 0;
                const double inner = minDim * (pass == 0 ? 0.10 : 0.08) * breathe;
                const double outer = minDim * (0.36 + (big ? 0.10 : 0.02)) * breathe;
                const double halfW = minDim * (big ? 0.060 : 0.040) * (0.85 + 0.25 * popHash01(i * 131u + 7u));
                auto pt = [&](double r, double side) {
                    return QPointF(center.x() + ca * r - sa * side, center.y() + sa * r + ca * side);
                };
                QPainterPath tower;
                tower.moveTo(pt(inner, halfW));
                tower.lineTo(pt(outer, halfW * 0.72));
                tower.lineTo(pt(outer, -halfW * 0.72));
                tower.lineTo(pt(inner, -halfW));
                tower.closeSubpath();
                painter.setBrush(palette[(i + pass * 2) % 4]);
                QPen outline(s.ink, std::max(1.5, minDim * 0.007));
                outline.setJoinStyle(Qt::MiterJoin);
                painter.setPen(outline);
                painter.drawPath(tower);
                // bright spine / window stripes
                painter.setPen(QPen(QColor(255, 255, 255, 180), std::max(1.0, minDim * 0.003)));
                painter.drawLine(pt(inner + (outer - inner) * 0.18, 0.0),
                                 pt(inner + (outer - inner) * 0.88, 0.0));
            }
        }
        // Central portal diamond/figure.
        QPainterPath portal;
        const double pr = minDim * 0.16 * breathe;
        for (int k = 0; k < 4; ++k) {
            const double a = rot * 1.7 + k * tau / 4.0;
            const QPointF p(center.x() + std::cos(a) * pr, center.y() + std::sin(a) * pr);
            if (k == 0) portal.moveTo(p); else portal.lineTo(p);
        }
        portal.closeSubpath();
        painter.setBrush(s.ink);
        painter.setPen(QPen(s.colorC, std::max(2.0, minDim * 0.010)));
        painter.drawPath(portal);
        QPainterPath innerPortal;
        for (int k = 0; k < 4; ++k) {
            const double a = -rot * 1.3 + k * tau / 4.0;
            const QPointF p(center.x() + std::cos(a) * pr * 0.55,
                            center.y() + std::sin(a) * pr * 0.55);
            if (k == 0) innerPortal.moveTo(p); else innerPortal.lineTo(p);
        }
        innerPortal.closeSubpath();
        painter.setBrush(s.colorB);
        painter.setPen(QPen(s.ink, std::max(1.5, minDim * 0.007)));
        painter.drawPath(innerPortal);

        // Scattered bokeh/confetti discs (deterministic, slowly drifting).
        const int bubbleCount = 86;
        for (int i = 0; i < bubbleCount; ++i) {
            const uint32_t seed = static_cast<uint32_t>(i * 977 + s.seed * 31.0);
            const double h1 = popHash01(seed + 1u);
            const double h2 = popHash01(seed + 2u);
            const double h3 = popHash01(seed + 3u);
            const double ang = tau * h1 + t * (0.12 + h3 * 0.25);
            const double rad =
                minDim * (0.10 + 0.42 * (0.35 + 0.65 * std::fmod(h2 + std::fabs(std::sin(t * 0.4 + i)) * 0.15, 1.0)));
            const QPointF p(center.x() + std::cos(ang) * rad,
                            center.y() + std::sin(ang) * rad * 0.86);
            const double rr = minDim * (0.006 + 0.024 * h3 * h3);
            const QColor c = palette[(i + 1) % 4];
            painter.setPen(i % 3 == 0 ? QPen(s.ink, std::max(1.2, minDim * 0.004)) : Qt::NoPen);
            painter.setBrush(c);
            painter.drawEllipse(p, rr, rr);
        }
    } else if (s.mode == QStringLiteral("warped_op_grid")) {
        const int cols = std::clamp(static_cast<int>(std::lround(s.density)), 4, 26);
        const int rows = std::max(4, static_cast<int>(std::lround(cols * h / std::max(1.0, w))));
        const double cw = w / cols;
        const double ch = h / rows;
        const double tphase = t * 1.7;
        auto warpPoint = [&](double u, double v) {
            const double baseX = u * cw;
            const double baseY = v * ch;
            const double wx =
                std::sin(v / rows * tau * 1.6 + tphase + s.seed) * s.warp * cw * 0.48 +
                std::sin((u + v) * 0.7 + tphase * 0.6) * s.warp * cw * 0.14;
            const double wy =
                std::cos(u / cols * tau * 1.35 - tphase * 0.8 + s.seed) * s.warp * ch * 0.42 +
                std::sin((u - v) * 0.6 - tphase * 0.4) * s.warp * ch * 0.14;
            return QPointF(baseX + wx, baseY + wy);
        };
        for (int r = -1; r <= rows; ++r) {
            for (int c = -1; c <= cols; ++c) {
                QPainterPath cellPath;
                cellPath.moveTo(warpPoint(c, r));
                cellPath.lineTo(warpPoint(c + 1, r));
                cellPath.lineTo(warpPoint(c + 1, r + 1));
                cellPath.lineTo(warpPoint(c, r + 1));
                cellPath.closeSubpath();
                const int pick = ((c + r) % 5 + 5) % 5;
                QColor fill = s.colorA;
                if (pick == 1) fill = s.colorB;
                else if (pick == 2) fill = s.colorC;
                else if (pick == 3) fill = s.ink;
                else if (pick == 4) fill = s.background.lighter(145);
                painter.setPen(QPen(s.ink, std::max(1.4, minDim * 0.0055)));
                painter.setBrush(fill);
                painter.drawPath(cellPath);

                // Dense polka/eye glyphs in alternating cells.
                if (pick == 0 || pick == 2 || (pick == 4 && ((c / 2 + r / 2) & 1) == 0)) {
                    const QPointF ctr(
                        (warpPoint(c, r).x() + warpPoint(c + 1, r + 1).x()) * 0.5,
                        (warpPoint(c, r).y() + warpPoint(c + 1, r + 1).y()) * 0.5);
                    const double rr = std::min(cw, ch) * (0.17 + 0.05 * std::sin(t * 2.0 + c + r));
                    painter.setPen(QPen(s.ink, std::max(1.2, minDim * 0.004)));
                    painter.setBrush(pick == 0 ? s.ink : (pick == 2 ? s.colorB : s.colorA));
                    painter.drawEllipse(ctr, rr, rr);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(pick == 0 ? s.colorC : s.background);
                    painter.drawEllipse(ctr, rr * 0.42, rr * 0.42);
                }
            }
        }
    } else {
        // comic_sunburst
        const QPointF center(
            w * 0.5 + std::sin(t * 0.9 + s.seed) * w * 0.035,
            h * 0.48 + std::cos(t * 0.7 + s.seed) * h * 0.035);
        const int rays = std::clamp(static_cast<int>(std::lround(s.density)), 4, 48);
        const double maxR = std::hypot(w, h) * 1.25;
        const double rot = angleRad + t * 0.30;
        const QColor rayColors[4] = {s.colorB, s.colorA, s.colorC, s.ink};
        for (int i = 0; i < rays; ++i) {
            const double a0 = rot + tau * i / rays;
            const double wFrac = 0.62 + 0.24 * std::sin(i * 2.3 + s.seed + std::sin(t * 0.4 + i));
            const double a1 = a0 + (tau / rays) * std::clamp(wFrac, 0.40, 0.96);
            QPainterPath wedge;
            wedge.moveTo(center);
            wedge.lineTo(center.x() + std::cos(a0) * maxR, center.y() + std::sin(a0) * maxR);
            wedge.lineTo(center.x() + std::cos(a1) * maxR, center.y() + std::sin(a1) * maxR);
            wedge.closeSubpath();
            painter.setPen(Qt::NoPen);
            painter.setBrush(rayColors[(i + static_cast<int>(s.seed)) & 3]);
            painter.drawPath(wedge);
        }
        // Ben-Day dot halo around the burst center.
        const double spacing = std::max(8.0, minDim / 46.0);
        QPainterPath dots;
        for (double y = -spacing; y < h + spacing; y += spacing) {
            const double rowOff = (static_cast<int>(std::round(y / spacing)) & 1) ? spacing * 0.5 : 0.0;
            for (double x = -spacing; x < w + spacing; x += spacing) {
                const QPointF p(x + rowOff, y);
                const double d = std::hypot(p.x() - center.x(), p.y() - center.y()) / minDim;
                if (d < 0.15 || d > 0.45) continue;
                const double band = std::fmod(d * 22.0 - t * 1.6 + s.seed, 2.0);
                if (band > 1.12) continue;
                const double rr = spacing * (0.16 + 0.10 * std::sin(d * 38.0 - t * 2.0));
                if (rr > 0.4) dots.addEllipse(p, rr, rr);
            }
        }
        QColor dotColor = s.ink;
        dotColor.setAlphaF(0.55);
        painter.setPen(Qt::NoPen);
        painter.setBrush(dotColor);
        painter.drawPath(dots);

        // Sharp central comic star / portal.
        const int starPoints = std::clamp(8 + static_cast<int>(std::lround(s.density * 0.25)), 8, 16);
        const double outerR = minDim * (0.19 + 0.02 * std::sin(t * 2.1)) * (0.85 + 0.3 * s.warp);
        const double innerR = outerR * 0.48;
        QPainterPath star;
        for (int i = 0; i < starPoints * 2; ++i) {
            const double a = rot * 1.4 + i * tau / (starPoints * 2);
            const double r = (i & 1) ? innerR : outerR;
            const QPointF p(center.x() + std::cos(a) * r, center.y() + std::sin(a) * r);
            if (i == 0) star.moveTo(p); else star.lineTo(p);
        }
        star.closeSubpath();
        painter.setBrush(s.colorC);
        painter.setPen(QPen(s.ink, std::max(2.0, minDim * 0.009)));
        painter.drawPath(star);
        painter.setBrush(s.ink);
        painter.setPen(QPen(QColor(255, 255, 255, 220), std::max(1.0, minDim * 0.004)));
        const double innerStar = innerR * 0.55;
        painter.drawEllipse(center, innerStar, innerStar);
    }
    painter.restore();
}

void renderComicInkNode(const QImage& src, QImage& output, QImage& scratch, int width,
                        int height, const QString& mode, double amount, int levels,
                        double inkAmount, double edgeWidth, double halftone, double dotSize,
                        int misreg, const QColor& inkColor, const QColor& rimColor,
                        const QColor& tintA, const QColor& tintB, double threshold) {
    if (output.format() != QImage::Format_ARGB32_Premultiplied ||
        output.width() != width || output.height() != height)
        output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    if (scratch.format() != QImage::Format_ARGB32 || scratch.width() != width ||
        scratch.height() != height)
        scratch = QImage(width, height, QImage::Format_ARGB32);
    if (src.isNull() || src.width() <= 0 || src.height() <= 0 || amount <= 0.001) {
        output.fill(Qt::transparent);
        return;
    }
    const bool benDay = mode == QStringLiteral("ben_day_only");
    const bool acid = mode == QStringLiteral("acid_posterize");
    const double edgeMul = benDay ? 0.18 : (acid ? 0.55 : 1.0);
    const double dotMul = benDay ? 1.25 : (acid ? 0.25 : 1.0);
    const int qLevels = std::clamp(levels, 2, 8);
    const double dotSpacing = std::max(3.0, dotSize);
    const double ca = std::cos(0.6108652382); // 35 degrees
    const double sa = std::sin(0.6108652382);
    const double ht = std::clamp(halftone * dotMul, 0.0, 1.0);
    const double globalAmount = std::clamp(amount, 0.0, 1.0);
    const double colorAmt = acid ? 1.0 : globalAmount;
    const int inkR = inkColor.red(), inkG = inkColor.green(), inkB = inkColor.blue();
    const int rimR = rimColor.red(), rimG = rimColor.green(), rimB = rimColor.blue();
    const int tintAR = tintA.red(), tintAG = tintA.green(), tintAB = tintA.blue();
    const int tintBR = tintB.red(), tintBG = tintB.green(), tintBB = tintB.blue();
    auto posterize = [&](int c) {
        const int idx = std::clamp((c * qLevels) / 256, 0, qLevels - 1);
        return (idx * 255) / (qLevels - 1);
    };

    // Pass 1: posterize + Ben-Day halftone into straight-ARGB scratch.
    for (int y = 0; y < height; ++y) {
        const QRgb* inScan = reinterpret_cast<const QRgb*>(
            src.constScanLine(std::min(y, src.height() - 1)));
        QRgb* midScan = reinterpret_cast<QRgb*>(scratch.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const QRgb px = inScan[std::min(x, src.width() - 1)];
            const int a = qAlpha(px);
            if (a == 0) {
                midScan[x] = 0;
                continue;
            }
            const int pr = (a == 255) ? qRed(px) : (qRed(px) * 255) / a;
            const int pg = (a == 255) ? qGreen(px) : (qGreen(px) * 255) / a;
            const int pb = (a == 255) ? qBlue(px) : (qBlue(px) * 255) / a;
            const double luma = (77 * pr + 150 * pg + 29 * pb) / (255.0 * 256.0);
            int nr = posterize(pr);
            int ng = posterize(pg);
            int nb = posterize(pb);
            if (acid) {
                // Acid posterize: push saturated midtones toward ink/yellow contrast.
                const double boost = 1.45;
                nr = std::clamp(static_cast<int>(128.0 + (nr - 128.0) * boost), 0, 255);
                ng = std::clamp(static_cast<int>(128.0 + (ng - 128.0) * boost), 0, 255);
                nb = std::clamp(static_cast<int>(128.0 + (nb - 128.0) * boost), 0, 255);
                if (luma < 0.32) {
                    nr = tintAR;
                    ng = tintAG;
                    nb = tintAB;
                } else if (luma > 0.78) {
                    nr = tintBR;
                    ng = tintBG;
                    nb = tintBB;
                }
            }
            if (ht > 0.01) {
                const double u = (x * ca + y * sa) / dotSpacing;
                const double v = (-x * sa + y * ca) / dotSpacing;
                const double fx = u - std::floor(u) - 0.5;
                const double fy = v - std::floor(v) - 0.5;
                const double dist = std::hypot(fx, fy);
                const double dotR = 0.46 * (1.0 - luma) * ht;
                if (dist < dotR) {
                    const double mix = std::clamp(0.62 * globalAmount, 0.0, 0.85);
                    const QColor dotColor = (luma > 0.58 && !acid) ? rimColor : inkColor;
                    const int dr = dotColor.red(), dg = dotColor.green(), db = dotColor.blue();
                    nr = static_cast<int>(nr + (dr - nr) * mix);
                    ng = static_cast<int>(ng + (dg - ng) * mix);
                    nb = static_cast<int>(nb + (db - nb) * mix);
                }
            }
            if (globalAmount < 0.999 && !acid) {
                nr = static_cast<int>(pr + (nr - pr) * globalAmount);
                ng = static_cast<int>(pg + (ng - pg) * globalAmount);
                nb = static_cast<int>(pb + (nb - pb) * globalAmount);
            }
            midScan[x] = qRgba(std::clamp(nr, 0, 255), std::clamp(ng, 0, 255),
                               std::clamp(nb, 0, 255), 255);
        }
    }

    // Pass 2: misregistration channel split + Sobel ink outline + alpha expansion.
    const int off = std::clamp(static_cast<int>(std::lround(edgeWidth)), 1, 4);
    const int dx = std::clamp(misreg, 0, 20);
    const double edgeNorm = 1.0 / 700.0;
    const double thresh = std::clamp(threshold, 0.0, 0.6);
    for (int y = 0; y < height; ++y) {
        const int y0 = std::clamp(y - off, 0, src.height() - 1);
        const int y1 = std::clamp(y + off, 0, src.height() - 1);
        const QRgb* rowC = reinterpret_cast<const QRgb*>(src.constScanLine(std::min(y, src.height() - 1)));
        const QRgb* rowU = reinterpret_cast<const QRgb*>(src.constScanLine(y0));
        const QRgb* rowD = reinterpret_cast<const QRgb*>(src.constScanLine(y1));
        const QRgb* midScan = reinterpret_cast<const QRgb*>(scratch.constScanLine(y));
        QRgb* outScan = reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const int xc = std::min(x, src.width() - 1);
            const int xl = std::clamp(x - off, 0, src.width() - 1);
            const int xr = std::clamp(x + off, 0, src.width() - 1);
            auto lumaPx = [](QRgb p) {
                return static_cast<double>(77 * qRed(p) + 150 * qGreen(p) + 29 * qBlue(p)) /
                       (255.0 * 256.0);
            };
            const double tl = lumaPx(rowU[xl]), tc = lumaPx(rowU[xc]), tr = lumaPx(rowU[xr]);
            const double ml = lumaPx(rowC[xl]), mr = lumaPx(rowC[xr]);
            const double bl = lumaPx(rowD[xl]), bc = lumaPx(rowD[xc]), brr = lumaPx(rowD[xr]);
            const double gx = (tr + 2.0 * mr + brr) - (tl + 2.0 * ml + bl);
            const double gy = (bl + 2.0 * bc + brr) - (tl + 2.0 * tc + tr);
            const double mag = std::sqrt(gx * gx + gy * gy);
            double edge = std::clamp((mag * edgeNorm) * inkAmount * 2.4 * edgeMul - thresh * 0.5,
                                     0.0, 1.0);
            const QRgb centerPx = rowC[xc];
            const int centerA = qAlpha(centerPx);
            const int xshiftL = std::clamp(x + dx, 0, width - 1);
            const int xshiftR = std::clamp(x - dx, 0, width - 1);
            const QRgb mL = midScan[xshiftL];
            const QRgb mC = midScan[x];
            const QRgb mR = midScan[xshiftR];
            int nr = (dx > 0) ? qRed(mL) : qRed(mC);
            int ng = qGreen(mC);
            int nb = (dx > 0) ? qBlue(mR) : qBlue(mC);
            // Neon rim on medium edges, hard ink on strong edges.
            if (edge > 0.28) {
                const double mix = std::clamp((edge - 0.28) * 1.35, 0.0, 0.95);
                nr = static_cast<int>(nr + (inkR - nr) * mix);
                ng = static_cast<int>(ng + (inkG - ng) * mix);
                nb = static_cast<int>(nb + (inkB - nb) * mix);
            } else if (edge > 0.06 && misreg > 0) {
                const double mix = std::clamp(edge * 1.8, 0.0, 0.5);
                nr = static_cast<int>(nr + (rimR - nr) * mix);
                ng = static_cast<int>(ng + (rimG - ng) * mix);
                nb = static_cast<int>(nb + (rimB - nb) * mix);
            }
            int outA = centerA;
            if (edge > 0.30) outA = std::max(outA, static_cast<int>(edge * 255.0));
            if (outA <= 0) {
                outScan[x] = 0;
                continue;
            }
            nr = std::clamp(nr, 0, 255);
            ng = std::clamp(ng, 0, 255);
            nb = std::clamp(nb, 0, 255);
            if (outA < 255) {
                nr = (nr * outA) / 255;
                ng = (ng * outA) / 255;
                nb = (nb * outA) / 255;
            }
            outScan[x] = qRgba(nr, ng, nb, outA);
        }
    }
}

const QImage& renderVisual(const CompiledGraph& compiled, uint64_t graphVersion, double time,
                           double beat, int width, int height, const QImage& noiseTile,
                           VisualRenderPool& pool, const ClipVectorTransform& clipTransform = {},
                           const LiveAudioTelemetry* telemetry = nullptr,
                           bool telemetryActive = false, bool previewAll = false) {
    if (width <= 0 || height <= 0) return pool.emptyImage;

    prepareVisualPlan(compiled, graphVersion, width, height, pool, previewAll);
    const NodeGraph& graph = compiled.graph;
    const size_t numNodes = graph.nodes.size();

    // A simple shape/pattern graph bakes the clip transform directly in vector space for
    // crisp edges; every other graph renders untransformed and receives the clip transform
    // once on the finished frame at the end. Non-centred anchors always use the frame path
    // so the pivot exactly matches ordinary clip items.
    const bool vectorFinal =
        pool.pureVectorFinal != 0 && std::fabs(clipTransform.anchorX) < 1e-4f &&
        std::fabs(clipTransform.anchorY) < 1e-4f;
    const ClipVectorTransform clipXform = vectorFinal ? clipTransform : ClipVectorTransform{};
    // Vector-final graphs bake the clip transform into the shape/pattern paint, so their
    // pixels depend on the clip transform. Cache only while that transform is identity.
    const bool clipIdentity =
        std::fabs(clipTransform.posXNorm) < 1e-5f && std::fabs(clipTransform.posYNorm) < 1e-5f &&
        std::fabs(clipTransform.scaleX - 1.0f) < 1e-5f &&
        std::fabs(clipTransform.scaleY - 1.0f) < 1e-5f &&
        std::fabs(clipTransform.rotationDeg) < 1e-4f;
    const bool nodeCacheAllowed = !(vectorFinal && !clipIdentity);
    const bool useLiveAudio =
        telemetryActive && telemetry != nullptr &&
        telemetry->version.load(std::memory_order_relaxed) == graphVersion;

    const QImage* resultPtr = nullptr;
    const QImage* lastVisualPtr = nullptr;
    bool foundOutput = false;

    for (const VisualPlanStep& step : pool.planSteps) {
        const size_t index = step.index;
        if (index >= numNodes) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        if (step.bypassed) {
            // Bypassed cables are already rewired through this node at compile time; the
            // node itself produces nothing (a bypassed Output yields an empty frame).
            pool.nodeOutputs[index] = &pool.emptyImage;
            pool.floatOutputs[index] = 0.0f;
            pool.hasFloatOutput[index] = 0;
            if (index < pool.particleStates.size()) {
                ParticleState& st = pool.particleStates[index];
                st.valid = false;
                st.hasCamera = false;
                st.points.clear();
                st.camera = OrbitCameraState{};
            }
            if (node.type == "output") {
                resultPtr = &pool.emptyImage;
                foundOutput = true;
            }
            continue;
        }
        const NodeTypeSpec* spec = step.spec;
        if (!spec) continue;
        const core::json& params = node.params;

        if (spec->domain == core::NodeDomain::Audio) {
            // Timer and Math/Vector are evaluated in the visual clock too, and before the
            // live-audio fast path so they stay reliable in visual-only graphs.
            if (node.type == "timer") {
                pool.floatOutputs[index] = evaluateTimerValue(time, beat, params);
                pool.hasFloatOutput[index] = 1;
                continue;
            }
            if (node.type == "math_op") {
                bool hasA = false, hasB = false;
                float a = 0.0f, b = 0.0f;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto aIt = nodeIt->second.find("a");
                    if (aIt != nodeIt->second.end() && aIt->second < numNodes &&
                        pool.hasFloatOutput[aIt->second]) {
                        hasA = true;
                        a = pool.floatOutputs[aIt->second];
                    }
                    const auto bIt = nodeIt->second.find("b");
                    if (bIt != nodeIt->second.end() && bIt->second < numNodes &&
                        pool.hasFloatOutput[bIt->second]) {
                        hasB = true;
                        b = pool.floatOutputs[bIt->second];
                    }
                }
                pool.floatOutputs[index] = evaluateMathOp(params, hasA, a, hasB, b);
                pool.hasFloatOutput[index] = 1;
                continue;
            }
            if (node.type == "time_slider") {
                pool.floatOutputs[index] = nodes::evaluateTimeSliderValue(time, beat, params);
                pool.hasFloatOutput[index] = 1;
                continue;
            }
            if (node.type == "fft_audio") {
                // Read the live FFT bands directly from AudioEngine (no audio cable needed).
                std::array<float, 3> bands{0.0f, 0.0f, 0.0f};
                const QString sourceMode = paramString(params, "source", "master");
                if (sourceMode == QStringLiteral("clip") && pool.clipId != 0) {
                    bands = AudioEngine::instance().clipFft(pool.clipId);
                } else {
                    bands = AudioEngine::instance().compositionFft();
                }
                const float fftGain = std::clamp(AudioEngine::instance().fftGain(), 0.0f, 2.0f);
                for (float& band : bands) band = std::clamp(band * fftGain, 0.0f, 1.0f);
                VisualFallbackModulator& fm = pool.fallbackMods[index];
                pool.floatOutputs[index] =
                    nodes::evaluateFftAudioValue(bands, params, time, fm.fftAudio);
                pool.hasFloatOutput[index] = 1;
                continue;
            }
            // Fast path: when the 48 kHz audio thread is running this graph version, read the
            // exact live DSP envelope / LFO / sequencer modulation in O(1) with zero JSON or
            // engine overhead.
            if (useLiveAudio && index < LiveAudioTelemetry::kMaxNodes) {
                pool.floatOutputs[index] =
                    telemetry->nodeMod[index].load(std::memory_order_relaxed);
                pool.hasFloatOutput[index] = 1;
                continue;
            }

            // Fallback path (visual-only or paused graph): evaluate using pre-configured
            // engines cached per `graphVersion` inside `pool.fallbackMods[index]`.
            VisualFallbackModulator& fm = pool.fallbackMods[index];
            if (node.type == "lfo") {
                const double rateHz =
                    std::max(0.0, static_cast<double>(paramFloat(params, "rate", 0.5f)));
                const double phase = std::fmod(time * rateHz, 1.0);
                const float depth = paramFloat(params, "depth", 1.0f);
                const QString wave = paramString(params, "wave", "sine");
                double w = std::sin(phase * 6.283185307179586);
                if (wave == QStringLiteral("saw")) w = phase * 2.0 - 1.0;
                else if (wave == QStringLiteral("square")) w = phase < 0.5 ? 1.0 : -1.0;
                pool.floatOutputs[index] = static_cast<float>(w) * depth;
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "envelope") {
                const double interval =
                    std::max(0.125, static_cast<double>(paramFloat(params, "beats", 1.0f)));
                const double localBeats =
                    beat - std::floor(beat / interval) * interval;
                const double bpmRate = (time > 1e-6 && beat > 1e-6) ? (beat / time) : 2.0;
                const double elapsed = localBeats / std::max(0.1, bpmRate);
                const double attack =
                    std::max(0.001, static_cast<double>(paramFloat(params, "attack", 0.01f)));
                const double decay =
                    std::max(0.001, static_cast<double>(paramFloat(params, "decay", 0.18f)));
                const double sustain =
                    std::clamp(static_cast<double>(paramFloat(params, "sustain", 0.65f)), 0.0, 1.0);
                double env = sustain;
                if (elapsed < attack)
                    env = elapsed / attack;
                else if (elapsed < attack + decay)
                    env = 1.0 + (sustain - 1.0) * ((elapsed - attack) / decay);
                pool.floatOutputs[index] = static_cast<float>(env);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "sequencer" && fm.sequencer) {
                core::SequencerConfig seqCfg = fm.baseSeqCfg;
                bool modulated = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    if (const auto cit = nodeIt->second.find("pad_x");
                        cit != nodeIt->second.end() && cit->second < numNodes &&
                        pool.hasFloatOutput[cit->second]) {
                        seqCfg.pad_x = std::clamp(
                            seqCfg.pad_x + pool.floatOutputs[cit->second] * 0.5f, 0.0f, 1.0f);
                        modulated = true;
                    }
                    if (const auto cit = nodeIt->second.find("pad_y");
                        cit != nodeIt->second.end() && cit->second < numNodes &&
                        pool.hasFloatOutput[cit->second]) {
                        seqCfg.pad_y = std::clamp(
                            seqCfg.pad_y + pool.floatOutputs[cit->second] * 0.5f, 0.0f, 1.0f);
                        modulated = true;
                    }
                }
                if (modulated) fm.sequencer->configure(seqCfg);
                pool.floatOutputs[index] = fm.sequencer->evaluateModulationAtBeat(beat);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "drum_sequencer" && fm.drumSequencer) {
                const double posBeat = std::max(0.0, beat);
                const int stepsPerBar = core::stepsPerStandardMeasure(fm.drumSeqCfg.step_interval);
                const int totalSteps = fm.drumSequencer->numSteps();
                const double stepPos = posBeat * (static_cast<double>(stepsPerBar) / 4.0);
                const int col = static_cast<int>(std::floor(stepPos)) % std::max(1, totalSteps);
                const int measureIdx = static_cast<int>(std::floor(posBeat / 4.0));
                float peakVel = 0.0f;
                for (int r = 0; r < fm.drumSequencer->numRows(); ++r) {
                    if (fm.drumSequencer->isMetaStepActive(measureIdx, col, r)) {
                        peakVel = std::max(peakVel, fm.drumSequencer->getCell(col, r));
                    }
                }
                const float stepPhase = static_cast<float>(stepPos - std::floor(stepPos));
                pool.floatOutputs[index] =
                    std::clamp(peakVel * std::exp(-stepPhase * 2.5f), 0.0f, 1.0f);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "euclidean_sequencer" && fm.euclideanSequencer) {
                const double posBeat = std::max(0.0, beat);
                const double barPos = std::fmod(posBeat / 4.0, 1.0);
                float peak = 0.0f;
                for (int r = 0; r < core::kNumEuclideanRings; ++r) {
                    const int len = std::max(1, fm.eucCfg.rings[static_cast<size_t>(r)].steps);
                    const double stepPos = barPos * len;
                    const int sIdx = static_cast<int>(std::floor(stepPos)) % len;
                    const float stepPhase = static_cast<float>(stepPos - std::floor(stepPos));
                    peak = std::max(
                        peak, fm.euclideanSequencer->ringStepValue(r, sIdx) *
                                  std::exp(-stepPhase * 3.2f));
                }
                pool.floatOutputs[index] = std::clamp(peak, 0.0f, 1.0f);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "m185_sequencer" && fm.m185Sequencer) {
                const int stIdx = fm.m185Sequencer->activeStageIndex(beat);
                const core::M185Step& st = fm.m185Cfg.steps[static_cast<size_t>(stIdx)];
                const float normPitch =
                    std::clamp(static_cast<float>(st.pitch - 36) / 48.0f, 0.1f, 1.0f);
                pool.floatOutputs[index] =
                    (st.gate == core::M185GateType::Rest) ? 0.0f : normPitch;
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "pumper" && fm.pumper) {
                pool.floatOutputs[index] = fm.pumper->evaluateAtBeat(beat);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "bouncing_balls" && fm.bouncingBalls) {
                float maxH = 0.0f;
                for (int b = 0; b < fm.ballsCfg.num_balls; ++b)
                    maxH = std::max(maxH, fm.bouncingBalls->ballHeightAtBeat(b, beat));
                pool.floatOutputs[index] = maxH;
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "bassline_generator") {
                // Visual-only fallback when audio telemetry is unavailable: beat envelope
                // (sidechain-style pulse) for mod visualisation.
                const double posBeat = std::max(0.0, beat);
                const float bf = static_cast<float>(posBeat - std::floor(posBeat));
                pool.floatOutputs[index] = std::clamp(std::exp(-bf * 4.5f), 0.0f, 1.0f);
                pool.hasFloatOutput[index] = 1;
            } else if (node.type == "synth" || node.type == "drum_synth" ||
                       node.type == "drum_player" || node.type == "karplus_strong" ||
                       node.type == "model_d" || node.type == "granulator" ||
                       node.type == "stutter" || node.type == "metallic" ||
                       node.type == "wavetable" || node.type == "transient_shaper" ||
                       node.type == "audio_analyze" || node.type == "arpeggiator") {
                const double posBeat = std::max(0.0, beat);
                const double beatFrac = posBeat - std::floor(posBeat);
                float envVal = static_cast<float>(std::exp(-beatFrac * 5.5)) * 0.65f;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("in");
                    if (cit != nodeIt->second.end() && cit->second < numNodes &&
                        pool.hasFloatOutput[cit->second]) {
                        envVal = std::max(envVal, pool.floatOutputs[cit->second]);
                    }
                }
                pool.floatOutputs[index] = std::clamp(envVal, 0.0f, 1.0f);
                pool.hasFloatOutput[index] = 1;
            }
            continue;
        }
        if (spec->domain != core::NodeDomain::Visual) continue;
        if (step.skip) continue;
        if (step.cacheable && nodeCacheAllowed && pool.nodeCacheValid[index]) {
            const QImage* cached = pool.nodeCacheExternal[index] ? &pool.externalImages[index]
                                                                  : &pool.slotImages[index];
            if (cached && !cached->isNull()) {
                pool.nodeOutputs[index] = cached;
                lastVisualPtr = cached;
                continue;
            }
        }

        auto inputImagePtr = [&](const char* port) -> const QImage* {
            if (!step.inputs) return &pool.emptyImage;
            const auto cableIt = step.inputs->find(port);
            if (cableIt == step.inputs->end() || cableIt->second >= numNodes)
                return &pool.emptyImage;
            const QImage* ptr = pool.nodeOutputs[cableIt->second];
            return (ptr && !ptr->isNull()) ? ptr : &pool.emptyImage;
        };

        auto inputWiredImagePtr = [&](const char* port) -> const QImage* {
            if (!step.inputs) return nullptr;
            const auto cableIt = step.inputs->find(port);
            if (cableIt == step.inputs->end() || cableIt->second >= numNodes) return nullptr;
            const QImage* ptr = pool.nodeOutputs[cableIt->second];
            return (ptr && !ptr->isNull() && ptr != &pool.emptyImage) ? ptr : nullptr;
        };

        auto inputParticlePtr = [&](const char* port) -> const ParticleState* {
            if (!step.inputs) return nullptr;
            const auto cableIt = step.inputs->find(port);
            if (cableIt == step.inputs->end() || cableIt->second >= numNodes) return nullptr;
            const ParticleState& st = pool.particleStates[cableIt->second];
            return st.valid ? &st : nullptr;
        };

        auto directDriveSource = [&](size_t sourceIndex) -> bool {
            if (sourceIndex >= numNodes) return false;
            const core::NodeGraphNode& sourceNode = compiled.graph.nodes[sourceIndex];
            if (sourceNode.type != "time_slider" && sourceNode.type != "fft_audio")
                return false;
            const auto driveIt = sourceNode.params.find("drive");
            const std::string drive =
                driveIt != sourceNode.params.end() && driveIt->is_string()
                    ? driveIt->get<std::string>()
                    : std::string("direct");
            return drive == "direct";
        };

        auto evalParam = [&](const char* key, float fallback) -> float {
            float base = paramFloat(params, key, fallback);
            if (!step.inputs) return base;
            const auto cableIt = step.inputs->find(key);
            if (cableIt == step.inputs->end() || cableIt->second >= numNodes) return base;
            if (!pool.hasFloatOutput[cableIt->second]) return base;
            const float modVal = pool.floatOutputs[cableIt->second];
            float low = 0.0f;
            float high = 1.0f;
            for (const core::NodeParamSpec& pSpec : spec->params) {
                if (pSpec.key == key) {
                    low = pSpec.minimum;
                    high = pSpec.maximum;
                    break;
                }
            }
            const float span = high - low;
            // Time Slider / FFT Audio in direct mode drive the whole parameter range
            // (0..1 -> [low, high]); other utility outputs keep the additive around-base
            // modulation so existing LFO/Timer patches still behave the same.
            if (directDriveSource(cableIt->second)) {
                return clamp(low + clamp(modVal, 0.0f, 1.0f) * span, low, high);
            }
            return clamp(base + modVal * span * 0.28f, low, high);
        };

        auto evalParamOn = [&](size_t targetIdx, const core::json& targetParams,
                               const NodeTypeSpec* targetSpec, const char* key,
                               float fallback) -> float {
            float base = paramFloat(targetParams, key, fallback);
            if (!targetSpec) return base;
            const auto nodeIt = compiled.inputs.find(targetIdx);
            if (nodeIt == compiled.inputs.end()) return base;
            const auto cableIt = nodeIt->second.find(key);
            if (cableIt == nodeIt->second.end() || cableIt->second >= numNodes) return base;
            if (!pool.hasFloatOutput[cableIt->second]) return base;
            const float modVal = pool.floatOutputs[cableIt->second];
            float low = 0.0f;
            float high = 1.0f;
            for (const core::NodeParamSpec& pSpec : targetSpec->params) {
                if (pSpec.key == key) {
                    low = pSpec.minimum;
                    high = pSpec.maximum;
                    break;
                }
            }
            const float span = high - low;
            if (directDriveSource(cableIt->second)) {
                return clamp(low + clamp(modVal, 0.0f, 1.0f) * span, low, high);
            }
            return clamp(base + modVal * span * 0.28f, low, high);
        };

        // Helper to paint a vector Shape or Pattern directly onto `painter` with an arbitrary
        // vector transform (combining the clip-level FFT/Transform and any in-graph Transform
        // node), so scaling or rotating a shape/pattern NEVER crops at an intermediate bitmap
        // boundary or shrinks a background canvas box.
        auto paintVectorShape = [&](QPainter& painter, size_t sIdx,
                                    const core::json& sParams, const NodeTypeSpec* sSpec,
                                    double extraPosX, double extraPosY, double extraScaleX,
                                    double extraScaleY, double extraRot) {
            const float size = clamp(evalParamOn(sIdx, sParams, sSpec, "size", 0.5f), 0.01f, 2.5f);
            const double baseExtent = std::min(width, height) * static_cast<double>(size);
            const double cx = width * 0.5 + clipXform.posXNorm * width + extraPosX;
            const double cy = height * 0.5 + clipXform.posYNorm * height + extraPosY;
            const double sx = static_cast<double>(clipXform.scaleX) * extraScaleX;
            const double sy = static_cast<double>(clipXform.scaleY) * extraScaleY;
            const double rot = static_cast<double>(clipXform.rotationDeg) + extraRot;

            painter.save();
            painter.translate(cx, cy);
            if (std::fabs(rot) > 1e-4) painter.rotate(rot);
            painter.scale(sx, sy);
            const QRectF rect(-baseExtent * 0.5, -baseExtent * 0.5, baseExtent, baseExtent);
            painter.setPen(Qt::NoPen);
            painter.setBrush(paramColor(sParams, "color", "#80FFD2"));
            if (paramString(sParams, "shape", "circle") == QStringLiteral("rect"))
                painter.drawRect(rect);
            else
                painter.drawEllipse(rect);
            painter.restore();
        };

        auto paintVectorPattern = [&](QPainter& painter, const QRect& fullRect, size_t pIdx,
                                      const core::json& pParams, const NodeTypeSpec* pSpec,
                                      double extraPosX, double extraPosY, double extraScaleX,
                                      double extraScaleY, double extraRot) {
            const QString mode = paramString(pParams, "mode", "lines");
            const double minDim = std::min(width, height);
            const double count = clamp(evalParamOn(pIdx, pParams, pSpec, "count", 18.0f), 1.0f, 96.0f);
            const double thickness =
                std::max(1.0, static_cast<double>(evalParamOn(pIdx, pParams, pSpec, "thickness", 0.02f)) *
                                  minDim);
            const double spacing =
                std::max(2.0, static_cast<double>(evalParamOn(pIdx, pParams, pSpec, "spacing", 0.08f)) *
                                  minDim);
            const double rotation = evalParamOn(pIdx, pParams, pSpec, "angle", 45.0f) +
                                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * 360.0 +
                                    static_cast<double>(clipXform.rotationDeg) + extraRot;
            const double backdrop =
                clamp(evalParamOn(pIdx, pParams, pSpec, "backdrop_opacity", 0.0f), 0.0f, 1.0f);
            if (backdrop > 0.001) {
                QColor background = paramColor(pParams, "background", "#000000");
                background.setAlphaF(backdrop);
                // Backdrop always fills the full uncropped canvas, never a shrunken box!
                painter.fillRect(fullRect, background);
            }
            const double cx = width * 0.5 + clipXform.posXNorm * width + extraPosX;
            const double cy = height * 0.5 + clipXform.posYNorm * height + extraPosY;
            const double sx = static_cast<double>(clipXform.scaleX) * extraScaleX;
            const double sy = static_cast<double>(clipXform.scaleY) * extraScaleY;
            const double avgScale = std::max(0.05, (std::fabs(sx) + std::fabs(sy)) * 0.5);

            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, thickness * avgScale < 3.5);
            const QColor baseColor = paramColor(pParams, "color", "#80FFD2");
            QPen pen(baseColor);
            pen.setWidthF(thickness);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.translate(cx, cy);
            painter.scale(sx, sy);

            if (mode == QStringLiteral("lines")) {
                painter.rotate(rotation);
                const double span = std::hypot(width, height) / std::max(0.15, avgScale) * 1.5;
                for (int i = 0; i < static_cast<int>(count); ++i) {
                    const double offset = (i - (count - 1.0) * 0.5) * spacing;
                    painter.drawLine(QPointF(-span, offset), QPointF(span, offset));
                }
            } else if (mode == QStringLiteral("rings")) {
                // Keep all concentric rings inside the circular safe radius (minDim * 0.44)
                // so no ring is ever sliced flat by the top or bottom 16:9 frame edge.
                const double maxRadius = minDim * 0.44;
                const double effSpacing = std::min(spacing, maxRadius / std::max(1.0, count));
                const double phase = std::fmod(
                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * effSpacing * 4.0,
                    effSpacing);
                for (int i = 0; i < static_cast<int>(count); ++i) {
                    const double radius = (i + 0.5) * effSpacing + phase;
                    if (radius > maxRadius * 1.06) continue;
                    if (radius > maxRadius * 0.85) {
                        QColor faded = baseColor;
                        const double fade = std::clamp(
                            (maxRadius * 1.06 - radius) / (maxRadius * 0.21), 0.0, 1.0);
                        faded.setAlphaF(baseColor.alphaF() * fade);
                        QPen fPen = pen;
                        fPen.setColor(faded);
                        painter.setPen(fPen);
                    } else {
                        painter.setPen(pen);
                    }
                    painter.drawEllipse(QPointF(0, 0), radius, radius);
                }
            } else {
                const double maxRadius = minDim * 0.44;
                const double turns = std::max(1.0, count / 6.0);
                const int steps = static_cast<int>(std::max(40.0, turns * 110.0));
                QPainterPath path;
                const double phase =
                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * 6.28318 +
                    rotation * 3.14159265 / 180.0;
                const double outerR = std::min(maxRadius, spacing * count * 0.5);
                for (int i = 0; i <= steps; ++i) {
                    const double t = static_cast<double>(i) / steps;
                    const double angle = t * turns * 6.28318 + phase;
                    const double radius = t * outerR;
                    const QPointF point(std::cos(angle) * radius, std::sin(angle) * radius);
                    if (i == 0) path.moveTo(point); else path.lineTo(point);
                }
                painter.drawPath(path);
            }
            painter.restore();
            painter.setRenderHint(QPainter::Antialiasing, true);
        };

        auto inputImage = [&](const char* port) -> const QImage& {
            return *inputImagePtr(port);
        };

        static const bool logTiming = std::getenv("RONA_NODES_DEBUG") != nullptr;
        perf::NodeScopedTimer nodePerf(node.type.c_str(), perf::perf().enabled(), logTiming);

        if (node.type == "points_generator") {
            ParticleState st;
            generateParticleState(
                st, paramString(params, "shape", "sphere"),
                static_cast<int>(std::lround(evalParam("count", 1400.0f))),
                evalParam("radius", 1.45f), evalParam("spread", 0.35f),
                evalParam("size", 1.0f), evalParam("seed", 7.0f),
                inputWiredImagePtr("texture"));
            pool.particleStates[index] = std::move(st);
            pool.nodeOutputs[index] = &pool.emptyImage;
            continue;
        }
        if (node.type == "particle_simulate") {
            ParticleState st;
            simulateParticleState(
                st, inputParticlePtr("in"), time, evalParam("lifetime", 4.5f),
                evalParam("speed", 0.65f), evalParam("spread", 0.55f),
                evalParam("gravity", 0.12f), evalParam("turbulence", 0.55f),
                evalParam("turb_scale", 0.85f), evalParam("air_resistance", 0.28f),
                evalParam("swirl", 0.7f), evalParam("time_scale", 1.0f),
                evalParam("seed", 7.0f), evalParam("size", 1.0f));
            pool.particleStates[index] = std::move(st);
            pool.nodeOutputs[index] = &pool.emptyImage;
            continue;
        }
        if (node.type == "orbit_camera") {
            pool.particleStates[index] = applyOrbitCameraState(
                inputParticlePtr("in"), time, evalParam("yaw", 28.0f),
                evalParam("pitch", 18.0f), evalParam("roll", 0.0f),
                evalParam("distance", 4.2f), evalParam("fov", 55.0f),
                evalParam("zoom", 1.0f), evalParam("auto_orbit", 14.0f),
                evalParam("target_x", 0.0f), evalParam("target_y", 0.0f),
                evalParam("target_z", 0.0f));
            pool.nodeOutputs[index] = &pool.emptyImage;
            continue;
        }

        if (node.type == "output") {
            const QImage* inPtr = inputImagePtr("in");
            resultPtr = (inPtr && !inPtr->isNull()) ? inPtr : &pool.emptyImage;
            pool.nodeOutputs[index] = resultPtr;
            foundOutput = true;
            continue;
        }

        // --- Standalone 3D engine nodes ------------------------------------------------
        // Descriptor nodes (mesh/material/geo/camera/light) store CPU descriptors in the
        // render pool; render3d consumes them and returns a normal Texture (QImage) so the
        // existing blend/output pipeline can composite it without extra node types.
        if (node.type == "mesh_primitive") {
            Visual3DNodeState& st = pool.threeD[index];
            const QString shape = paramString(params, "shape", "sphere");
            st.mesh.shape = shape == QStringLiteral("box")     ? engine3d::MeshShape::Box
                            : shape == QStringLiteral("torus") ? engine3d::MeshShape::Torus
                            : shape == QStringLiteral("plane") ? engine3d::MeshShape::Plane
                            : shape == QStringLiteral("cylinder")
                                ? engine3d::MeshShape::Cylinder
                            : shape == QStringLiteral("cone") ? engine3d::MeshShape::Cone
                            : shape == QStringLiteral("capsule")
                                ? engine3d::MeshShape::Capsule
                            : shape == QStringLiteral("disc") ? engine3d::MeshShape::Disc
                            : shape == QStringLiteral("grid") ? engine3d::MeshShape::Grid
                                : engine3d::MeshShape::Sphere;
            st.mesh.size = clamp(evalParam("size", 1.0f), 0.05f, 8.0f);
            st.mesh.segments =
                std::clamp(static_cast<int>(std::lround(evalParam("segments", 24.0f))), 3, 96);
            st.mesh.rings =
                std::clamp(static_cast<int>(std::lround(evalParam("rings", 12.0f))), 2, 48);
            st.meshValid = true;
            uint64_t sig = genHashMix(1469598103934665603ull, node.id);
            sig = genHashString(sig, node.type);
            sig = genHashString(sig, shape.toStdString());
            sig = genHashFloat(sig, st.mesh.size);
            sig = genHashMix(sig, static_cast<uint64_t>(st.mesh.segments));
            sig = genHashMix(sig, static_cast<uint64_t>(st.mesh.rings));
            st.genSignature = sig;
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "gltf_mesh") {
            Visual3DNodeState& st = pool.threeD[index];
            st.mesh.shape = engine3d::MeshShape::Gltf;
            st.mesh.assetPath = paramString(params, "path", "").toStdString();
            // Mesh/primitive index are legacy hidden params (not exposed on the node).
            st.mesh.meshIndex =
                std::max(0, static_cast<int>(std::lround(paramFloat(params, "mesh_index", 0.0f))));
            st.mesh.primitiveIndex = std::max(
                0, static_cast<int>(std::lround(paramFloat(params, "primitive_index", 0.0f))));
            st.mesh.animationIndex = std::clamp(
                static_cast<int>(std::lround(evalParam("animation", 0.0f))), -1, 64);
            st.mesh.animationSpeed = clamp(evalParam("anim_speed", 1.0f), -4.0f, 4.0f);
            st.meshValid = !st.mesh.assetPath.empty();
            uint64_t sig = genHashMix(1469598103934665603ull, node.id);
            sig = genHashString(sig, node.type);
            sig = genHashString(sig, st.mesh.assetPath);
            sig = genHashMix(sig, static_cast<uint64_t>(st.mesh.meshIndex));
            sig = genHashMix(sig, static_cast<uint64_t>(st.mesh.primitiveIndex));
            st.genSignature = sig;
#if defined(RONA_HAVE_3D)
            // Expose the embedded glTF material on the node's `material` output port, with
            // the node's PBR sliders applied as overrides when changed from neutral values.
            if (st.meshValid && core::engine3DEnabled()) {
                engine3d::MaterialDesc embedded;
                if (engine3d::queryGltfMaterial(st.mesh.assetPath, st.mesh.meshIndex,
                                                st.mesh.primitiveIndex, embedded)) {
                    const QColor tint = paramColor(params, "color", "#FFFFFF");
                    embedded.baseColor.r *= static_cast<float>(tint.redF());
                    embedded.baseColor.g *= static_cast<float>(tint.greenF());
                    embedded.baseColor.b *= static_cast<float>(tint.blueF());
                    const float metallic = clamp(evalParam("metallic", 1.0f), 0.0f, 1.0f);
                    if (std::fabs(metallic - 1.0f) > 1e-4f) embedded.metallic = metallic;
                    const float roughness =
                        clamp(evalParam("roughness", 1.0f), 0.04f, 1.0f);
                    if (std::fabs(roughness - 1.0f) > 1e-4f) embedded.roughness = roughness;
                    const float emission = clamp(evalParam("emission", 0.0f), 0.0f, 4.0f);
                    if (emission > 1e-4f) {
                        embedded.emissiveColor = {0.0f, 0.0f, 0.0f, 1.0f};
                        embedded.emission = emission;
                    }
                    const float opacity = clamp(evalParam("opacity", 1.0f), 0.05f, 1.0f);
                    if (std::fabs(opacity - 1.0f) > 1e-4f) embedded.opacity = opacity;
                    const float normalScale =
                        clamp(evalParam("normal_scale", 1.0f), 0.0f, 4.0f);
                    if (std::fabs(normalScale - 1.0f) > 1e-4f)
                        embedded.gltfNormalScale = normalScale;
                    const float occlusionStrength =
                        clamp(evalParam("occlusion_strength", 1.0f), 0.0f, 1.0f);
                    if (std::fabs(occlusionStrength - 1.0f) > 1e-4f)
                        embedded.gltfOcclusionStrength = occlusionStrength;
                    if (!paramBool(params, "use_texture", true)) {
                        embedded.useTexture = false;
                        embedded.gltfBaseColorTexture = -1;
                        embedded.gltfMetallicRoughnessTexture = -1;
                        embedded.gltfNormalTexture = -1;
                        embedded.gltfOcclusionTexture = -1;
                        embedded.gltfEmissiveTexture = -1;
                    }
                    st.material = std::move(embedded);
                    st.materialValid = true;
                }
            }
#endif
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "material3d") {
            Visual3DNodeState& st = pool.threeD[index];
            bool hasBase = false;
            if (step.inputs) {
                const auto it = step.inputs->find("base");
                if (it != step.inputs->end() && it->second < numNodes) {
                    const Visual3DNodeState& bs = pool.threeD[it->second];
                    if (bs.materialValid) {
                        st.material = bs.material;
                        st.texture = bs.texture;
                        st.mrTexture = bs.mrTexture;
                        st.normalTexture = bs.normalTexture;
                        st.occlusionTexture = bs.occlusionTexture;
                        st.emissiveTexture = bs.emissiveTexture;
                        hasBase = true;
                    }
                }
            }
            auto overrideField = [&](const char* key) {
                return !hasBase || paramBool(params, key, false);
            };
            if (overrideField("override_color")) {
                const QColor base = paramColor(params, "color", "#D8DDE4");
                st.material.baseColor = {static_cast<float>(base.redF()),
                                         static_cast<float>(base.greenF()),
                                         static_cast<float>(base.blueF()),
                                         static_cast<float>(base.alphaF())};
            }
            if (overrideField("override_metallic"))
                st.material.metallic = clamp(evalParam("metallic", 0.1f), 0.0f, 1.0f);
            if (overrideField("override_roughness"))
                st.material.roughness = clamp(evalParam("roughness", 0.45f), 0.04f, 1.0f);
            if (overrideField("override_emission")) {
                st.material.emission = clamp(evalParam("emission", 0.0f), 0.0f, 4.0f);
                // Replaces any embedded glTF emissive factor/map with the node glow.
                st.material.emissiveColor = {0.0f, 0.0f, 0.0f, 1.0f};
            }
            if (overrideField("override_opacity"))
                st.material.opacity = clamp(evalParam("opacity", 1.0f), 0.05f, 1.0f);
            if (overrideField("override_unlit"))
                st.material.unlit = paramBool(params, "unlit", false);
            const float normalScale = clamp(evalParam("normal_scale", 1.0f), 0.0f, 4.0f);
            if (!hasBase || std::fabs(normalScale - 1.0f) > 1e-4f)
                st.material.gltfNormalScale = normalScale;
            const float occlusionStrength =
                clamp(evalParam("occlusion_strength", 1.0f), 0.0f, 1.0f);
            if (!hasBase || std::fabs(occlusionStrength - 1.0f) > 1e-4f)
                st.material.gltfOcclusionStrength = occlusionStrength;
            const QImage* wiredTexture = inputWiredImagePtr("texture");
            const bool useTexture = paramBool(params, "use_texture", true);
            if (wiredTexture) {
                st.texture = wiredTexture;
                // Keep gltfPath so PBR maps (metallic-roughness/normal/occlusion/emissive)
                // still resolve from the glTF material; the node texture overrides only
                // the base color map.
                st.material.useTexture = true;
            } else if (!hasBase) {
                st.material.useTexture = useTexture;
            } else if (!useTexture) {
                st.material.useTexture = false;
                st.material.gltfPath.clear();
                st.texture = nullptr;
            }
            if (const QImage* mr = inputWiredImagePtr("metallic_roughness"))
                st.mrTexture = mr;
            if (const QImage* normal = inputWiredImagePtr("normal"))
                st.normalTexture = normal;
            if (const QImage* occ = inputWiredImagePtr("occlusion"))
                st.occlusionTexture = occ;
            if (const QImage* emis = inputWiredImagePtr("emissive"))
                st.emissiveTexture = emis;
            st.materialValid = true;
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "geo3d") {
            Visual3DNodeState& st = pool.threeD[index];
            auto sourceOf = [&](const char* port) -> int {
                if (!step.inputs) return -1;
                const auto it = step.inputs->find(port);
                if (it == step.inputs->end() || it->second >= numNodes) return -1;
                return static_cast<int>(it->second);
            };
            const int meshSrc = sourceOf("mesh");
            const int matSrc = sourceOf("material");
            if (meshSrc >= 0 && pool.threeD[static_cast<size_t>(meshSrc)].meshValid) {
                st.geometry.mesh = pool.threeD[static_cast<size_t>(meshSrc)].mesh;
                st.geometryValid = true;
            }
            if (matSrc >= 0 && pool.threeD[static_cast<size_t>(matSrc)].materialValid) {
                const Visual3DNodeState& ms = pool.threeD[static_cast<size_t>(matSrc)];
                st.geometry.material = ms.material;
                st.texture = ms.texture;
                st.mrTexture = ms.mrTexture;
                st.normalTexture = ms.normalTexture;
                st.occlusionTexture = ms.occlusionTexture;
                st.emissiveTexture = ms.emissiveTexture;
                st.geometry.useAssetMaterial = false;
            } else {
                // Material is opt-in: an unconnected geo3d material uses the default
                // neutral material (no glTF texture/material is applied automatically).
                st.geometry.material = engine3d::MaterialDesc{};
                st.geometry.useAssetMaterial = false;
            }
            st.geometry.position[0] = clamp(evalParam("pos_x", 0.0f), -100.0f, 100.0f);
            st.geometry.position[1] = clamp(evalParam("pos_y", 0.0f), -100.0f, 100.0f);
            st.geometry.position[2] = clamp(evalParam("pos_z", 0.0f), -100.0f, 100.0f);
            st.geometry.rotationDeg[0] = evalParam("rot_x", 0.0f);
            st.geometry.rotationDeg[1] = evalParam("rot_y", 0.0f);
            st.geometry.rotationDeg[2] = evalParam("rot_z", 0.0f);
            st.geometry.scale = clamp(evalParam("scale", 1.0f), 0.05f, 8.0f);
            st.geometry.scaleXYZ[0] = clamp(evalParam("scale_x", 1.0f), 0.05f, 8.0f);
            st.geometry.scaleXYZ[1] = clamp(evalParam("scale_y", 1.0f), 0.05f, 8.0f);
            st.geometry.scaleXYZ[2] = clamp(evalParam("scale_z", 1.0f), 0.05f, 8.0f);
            st.instancesValid = false;
            st.instances.clear();
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "geo_instancer3d") {
            Visual3DNodeState& st = pool.threeD[index];
            auto sourceOf = [&](const char* port) -> int {
                if (!step.inputs) return -1;
                const auto it = step.inputs->find(port);
                if (it == step.inputs->end() || it->second >= numNodes) return -1;
                return static_cast<int>(it->second);
            };
            const int src = sourceOf("geometry");
            if (src >= 0 && pool.threeD[static_cast<size_t>(src)].geometryValid) {
                const Visual3DNodeState& gs = pool.threeD[static_cast<size_t>(src)];
                st.geometry = gs.geometry;
                st.texture = gs.texture;
                st.mrTexture = gs.mrTexture;
                st.normalTexture = gs.normalTexture;
                st.occlusionTexture = gs.occlusionTexture;
                st.emissiveTexture = gs.emissiveTexture;
                st.geometryValid = true;
                st.instances.clear();
                const QString mode = paramString(params, "mode", "grid");
                const int countX = std::clamp(
                    static_cast<int>(std::lround(evalParam("count_x", 3.0f))), 1, 16);
                const int countY = std::clamp(
                    static_cast<int>(std::lround(evalParam("count_y", 1.0f))), 1, 16);
                const float sx = clamp(evalParam("spacing_x", 1.2f), -10.0f, 10.0f);
                const float sy = clamp(evalParam("spacing_y", 1.2f), -10.0f, 10.0f);
                const float radius = clamp(evalParam("radius", 2.0f), 0.05f, 20.0f);
                const float startDeg = evalParam("start_angle", 0.0f);
                const float arcDeg = clamp(evalParam("arc_deg", 360.0f), 0.0f, 360.0f);
                auto pushInstance = [&](float dx, float dy, float dz, float rotYDeg) {
                    engine3d::GeometryDesc g = gs.geometry;
                    g.position[0] += dx;
                    g.position[1] += dy;
                    g.position[2] += dz;
                    g.rotationDeg[1] += rotYDeg;
                    st.instances.push_back(g);
                };
                if (mode == QStringLiteral("linear")) {
                    for (int i = 0; i < countX; ++i) pushInstance(i * sx, 0.0f, 0.0f, 0.0f);
                } else if (mode == QStringLiteral("radial")) {
                    const float step = countX > 0 ? arcDeg / static_cast<float>(countX) : 0.0f;
                    for (int i = 0; i < countX; ++i) {
                        const float a = (startDeg + i * step) * 0.01745329252f;
                        pushInstance(std::cos(a) * radius, 0.0f, std::sin(a) * radius,
                                     -(startDeg + i * step));
                    }
                } else {
                    for (int iy = 0; iy < countY; ++iy)
                        for (int ix = 0; ix < countX; ++ix)
                            pushInstance(ix * sx, iy * sy, 0.0f, 0.0f);
                }
                st.instancesValid = !st.instances.empty();
            } else {
                st.geometryValid = false;
                st.instancesValid = false;
                st.instances.clear();
            }
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }

        // --- Generative geometry nodes (voxelize -> points -> space colonization -> SDF
        // -> surface-nets mesh -> baked vertex AO). Heavy CPU stages are cached per node
        // by content signature so static patches compute once. ------------------------
        if (node.type == "voxelize" || node.type == "voxel_points" ||
            node.type == "space_colonization" || node.type == "branch_sdf" ||
            node.type == "sdf_mesh" || node.type == "mesh_ao") {
            Visual3DNodeState& st = pool.threeD[index];
            auto sourceOf = [&](const char* port) -> int {
                if (!step.inputs) return -1;
                const auto it = step.inputs->find(port);
                if (it == step.inputs->end() || it->second >= numNodes) return -1;
                return static_cast<int>(it->second);
            };
            const int srcIndex = node.type == "voxelize"       ? sourceOf("mesh")
                                 : node.type == "voxel_points" ? sourceOf("voxels")
                                 : node.type == "space_colonization" ? sourceOf("points")
                                 : node.type == "branch_sdf"        ? sourceOf("branches")
                                 : node.type == "sdf_mesh"          ? sourceOf("sdf")
                                                                    : sourceOf("mesh");
            const Visual3DNodeState* src =
                srcIndex >= 0 ? &pool.threeD[static_cast<size_t>(srcIndex)] : nullptr;
            uint64_t sig = genHashMix(1469598103934665603ull, node.id);
            sig = genHashString(sig, node.type);
            if (src) sig = genHashMix(sig, src->genSignature);

            if (node.type == "voxelize") {
                const int resolution = std::clamp(
                    static_cast<int>(std::lround(evalParam("resolution", 32.0f))), 4, 64);
                const bool fill = paramBool(params, "fill", true);
                sig = genHashMix(sig, static_cast<uint64_t>(resolution));
                sig = genHashMix(sig, fill ? 1u : 0u);
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
#if defined(RONA_HAVE_3D)
                    if (src && src->meshValid) {
                        engine3d::CustomMesh cpu;
                        if (engine3d::buildCpuMesh(src->mesh, cpu)) {
                            const generative::TriangleMesh tri =
                                triangleMeshFromRender(cpu, src->mesh.size);
                            cache.voxels = std::make_shared<const generative::VoxelGrid>(
                                generative::voxelizeMesh(tri, resolution, fill,
                                                         src->mesh.size));
                        }
                    }
#else
                    (void)resolution;
                    (void)fill;
#endif
                }
                st.voxels = cache.voxels;
                st.genSignature = sig;
            } else if (node.type == "voxel_points") {
                const int stride = std::clamp(
                    static_cast<int>(std::lround(evalParam("stride", 2.0f))), 1, 8);
                const float jitter = clamp(evalParam("jitter", 0.0f), 0.0f, 1.0f);
                const uint32_t seed = static_cast<uint32_t>(std::max(
                    0.0f, std::round(evalParam("seed", 7.0f))));
                sig = genHashMix(sig, static_cast<uint64_t>(stride));
                sig = genHashFloat(sig, jitter);
                sig = genHashMix(sig, seed);
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
                    if (src && src->voxels) {
                        cache.points = std::make_shared<const generative::PointCloud>(
                            generative::voxelGridPoints(*src->voxels, stride, jitter, seed));
                    }
                }
                st.points = cache.points;
                st.genSignature = sig;
            } else if (node.type == "space_colonization") {
                const generative::Vec3 root{clamp(evalParam("root_x", 0.0f), -1.0f, 1.0f),
                                            clamp(evalParam("root_y", -0.42f), -1.0f, 1.0f),
                                            clamp(evalParam("root_z", 0.0f), -1.0f, 1.0f)};
                const float stepSize = clamp(evalParam("step", 0.025f), 0.005f, 0.2f);
                const float influence = clamp(evalParam("influence", 0.18f), 0.02f, 0.8f);
                const float kill = clamp(evalParam("kill", 0.055f), 0.01f, 0.5f);
                const int maxNodes = std::clamp(
                    static_cast<int>(std::lround(evalParam("max_nodes", 900.0f))), 50, 2000);
                sig = genHashFloat(sig, root.x);
                sig = genHashFloat(sig, root.y);
                sig = genHashFloat(sig, root.z);
                sig = genHashFloat(sig, stepSize);
                sig = genHashFloat(sig, influence);
                sig = genHashFloat(sig, kill);
                sig = genHashMix(sig, static_cast<uint64_t>(maxNodes));
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
                    if (src && src->points) {
                        cache.branches = std::make_shared<const generative::BranchSkeleton>(
                            generative::spaceColonization(*src->points, root, stepSize,
                                                          influence, kill, maxNodes));
                    }
                }
                st.branches = cache.branches;
                st.genSignature = sig;
            } else if (node.type == "branch_sdf") {
                const int resolution = std::clamp(
                    static_cast<int>(std::lround(evalParam("resolution", 36.0f))), 8, 64);
                const float radius = clamp(evalParam("radius", 0.025f), 0.005f, 0.1f);
                const float smoothness =
                    clamp(evalParam("smoothness", 0.008f), 0.0f, 0.05f);
                sig = genHashMix(sig, static_cast<uint64_t>(resolution));
                sig = genHashFloat(sig, radius);
                sig = genHashFloat(sig, smoothness);
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
                    if (src && src->branches) {
                        cache.sdf = std::make_shared<const generative::SdfField>(
                            generative::skeletonToSdf(*src->branches, resolution, radius,
                                                      smoothness));
                    }
                }
                st.sdf = cache.sdf;
                st.genSignature = sig;
            } else if (node.type == "sdf_mesh") {
                const float iso = clamp(evalParam("iso", 0.0f), -0.05f, 0.05f);
                sig = genHashFloat(sig, iso);
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
                    if (src && src->sdf) {
                        auto tri = std::make_shared<generative::TriangleMesh>(
                            generative::sdfToMesh(*src->sdf, iso));
                        if (!tri->positions.empty() && !tri->indices.empty()) {
                            cache.generatedMesh = tri;
                            cache.renderMesh = makeRenderMesh(*tri);
                        }
                    }
                }
                if (cache.generatedMesh && cache.renderMesh) {
                    applyGeneratedMesh(st.mesh, cache.renderMesh,
                                       cache.generatedMesh->sourceSize);
                    st.meshValid = true;
                    st.generatedMesh = cache.generatedMesh;
                    st.sdf = src ? src->sdf : nullptr;
                }
                st.genSignature = sig;
            } else if (node.type == "mesh_ao") {
                const float strength = clamp(evalParam("strength", 1.0f), 0.0f, 2.0f);
                const float radius = clamp(evalParam("radius", 0.12f), 0.01f, 0.5f);
                const int samples = std::clamp(
                    static_cast<int>(std::lround(evalParam("samples", 6.0f))), 2, 16);
                sig = genHashFloat(sig, strength);
                sig = genHashFloat(sig, radius);
                sig = genHashMix(sig, static_cast<uint64_t>(samples));
                GenerativeNodeCacheEntry& cache = pool.generativeCache[index];
                if (cache.signature != sig) {
                    cache = GenerativeNodeCacheEntry{};
                    cache.signature = sig;
                    if (src && src->meshValid) {
                        generative::TriangleMesh tri;
                        bool haveMesh = false;
                        if (src->generatedMesh) {
                            tri = *src->generatedMesh;
                            haveMesh = true;
                        } else {
#if defined(RONA_HAVE_3D)
                            engine3d::CustomMesh cpu;
                            if (engine3d::buildCpuMesh(src->mesh, cpu)) {
                                tri = triangleMeshFromRender(cpu, src->mesh.size);
                                haveMesh = true;
                            }
#endif
                        }
                        if (haveMesh) {
                            if (src->sdf) {
                                tri = generative::applySdfAmbientOcclusion(
                                    tri, *src->sdf, radius, strength, samples);
                            } else {
                                // Generic fallback: approximate occluders with a coarse
                                // solid voxel grid when no SDF is available upstream.
                                const generative::VoxelGrid occ =
                                    generative::voxelizeMesh(tri, 24, true, tri.sourceSize);
                                tri = generative::applyVoxelAmbientOcclusion(
                                    tri, occ, radius, strength, samples);
                            }
                            auto meshPtr = std::make_shared<generative::TriangleMesh>(
                                std::move(tri));
                            cache.generatedMesh = meshPtr;
                            cache.renderMesh = makeRenderMesh(*meshPtr);
                        }
                    }
                }
                if (cache.generatedMesh && cache.renderMesh && src) {
                    st.mesh = src->mesh;
                    st.mesh.shape = engine3d::MeshShape::Custom;
                    st.mesh.customMesh = cache.renderMesh;
                    st.meshValid = true;
                    st.generatedMesh = cache.generatedMesh;
                    st.sdf = src->sdf;
                }
                st.genSignature = sig;
            }
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "camera3d") {
            Visual3DNodeState& st = pool.threeD[index];
            st.camera.position[0] = clamp(evalParam("pos_x", 0.0f), -100.0f, 100.0f);
            st.camera.position[1] = clamp(evalParam("pos_y", 0.0f), -100.0f, 100.0f);
            st.camera.position[2] = clamp(evalParam("pos_z", 4.0f), -100.0f, 100.0f);
            st.camera.target[0] = clamp(evalParam("target_x", 0.0f), -100.0f, 100.0f);
            st.camera.target[1] = clamp(evalParam("target_y", 0.0f), -100.0f, 100.0f);
            st.camera.target[2] = clamp(evalParam("target_z", 0.0f), -100.0f, 100.0f);
            st.camera.fovDeg = clamp(evalParam("fov", 45.0f), 10.0f, 120.0f);
            st.camera.nearZ = clamp(evalParam("near_z", 0.1f), 0.01f, 5.0f);
            st.camera.farZ = clamp(evalParam("far_z", 100.0f), 1.0f, 300.0f);
            st.cameraValid = true;
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "light3d") {
            Visual3DNodeState& st = pool.threeD[index];
            const QString kind = paramString(params, "type", "directional");
            st.light.type = kind == QStringLiteral("point")   ? engine3d::LightType::Point
                            : kind == QStringLiteral("spot")  ? engine3d::LightType::Spot
                            : kind == QStringLiteral("ambient")
                                ? engine3d::LightType::Ambient
                                : engine3d::LightType::Directional;
            const QColor col = paramColor(params, "color", "#FFFFFF");
            st.light.color = {static_cast<float>(col.redF()),
                              static_cast<float>(col.greenF()),
                              static_cast<float>(col.blueF()), 1.0f};
            st.light.intensity = clamp(evalParam("intensity", 1.6f), 0.0f, 16.0f);
            st.light.position[0] = clamp(evalParam("pos_x", 3.0f), -100.0f, 100.0f);
            st.light.position[1] = clamp(evalParam("pos_y", 4.0f), -100.0f, 100.0f);
            st.light.position[2] = clamp(evalParam("pos_z", 4.0f), -100.0f, 100.0f);
            st.light.direction[0] = clamp(evalParam("dir_x", -0.35f), -1.0f, 1.0f);
            st.light.direction[1] = clamp(evalParam("dir_y", -1.0f), -1.0f, 1.0f);
            st.light.direction[2] = clamp(evalParam("dir_z", -0.45f), -1.0f, 1.0f);
            st.light.range = clamp(evalParam("range", 12.0f), 0.25f, 40.0f);
            st.light.coneInnerDeg = clamp(evalParam("cone_inner", 24.0f), 1.0f, 85.0f);
            st.light.coneOuterDeg = clamp(evalParam("cone_outer", 40.0f), 2.0f, 89.0f);
            st.light.castShadow = paramBool(params, "cast_shadow", true);
            st.lightValid = true;
            pool.nodeOutputs[index] = &pool.emptyImage;
            lastVisualPtr = &pool.emptyImage;
            continue;
        }
        if (node.type == "render3d") {
            engine3d::RenderRequest req;
            req.width = width;
            req.height = height;
            req.time = time;
            req.internalScale = clamp(evalParam("render_scale", 1.0f), 0.25f, 1.0f);
            const QColor clear = paramColor(params, "clear_color", "#000000");
            req.clearColor = {static_cast<float>(clear.redF()),
                              static_cast<float>(clear.greenF()),
                              static_cast<float>(clear.blueF()),
                              clamp(evalParam("clear_alpha", 0.0f), 0.0f, 1.0f)};
            req.ambient = clamp(evalParam("ambient", 0.0f), 0.0f, 2.0f);
            req.exposure = clamp(evalParam("exposure", 1.0f), 0.05f, 5.0f);
            req.shadows = paramBool(params, "shadows", true);
            req.shadowStrength = clamp(evalParam("shadow_strength", 0.65f), 0.0f, 1.0f);
            req.environmentBackground = paramBool(params, "environment_background", false);
            req.environmentIntensity =
                clamp(evalParam("environment_intensity", 1.0f), 0.0f, 4.0f);
            req.environmentRotationDeg =
                clamp(evalParam("environment_rotation", 0.0f), 0.0f, 360.0f);
            req.msaa = paramBool(params, "msaa", false);
            const QString toneMode = paramString(params, "tone_map", "aces");
            req.toneMap = toneMode == QStringLiteral("reinhard") ? 1
                          : toneMode == QStringLiteral("linear") ? 2
                                                                 : 0;
            auto sourceIndex = [&](const char* port) -> int {
                if (!step.inputs) return -1;
                const auto it = step.inputs->find(port);
                if (it == step.inputs->end() || it->second >= numNodes) return -1;
                return static_cast<int>(it->second);
            };
            for (const char* geoPort : {"geo1", "geo2", "geo3", "geo4", "geo5", "geo6",
                                        "geo7", "geo8"}) {
                const int src = sourceIndex(geoPort);
                if (src < 0) continue;
                const Visual3DNodeState& gs = pool.threeD[static_cast<size_t>(src)];
                if (!gs.geometryValid) continue;
                auto fillTexture = [](engine3d::TextureDesc& dst, const QImage* image) {
                    if (image && !image->isNull()) {
                        dst.width = image->width();
                        dst.height = image->height();
                        dst.stride = static_cast<int>(image->bytesPerLine());
                        dst.bgra = image->constBits();
                    } else {
                        dst = {};
                    }
                };
                auto pushGeometry = [&](engine3d::GeometryDesc g) {
                    fillTexture(g.material.texture, gs.texture);
                    fillTexture(g.material.metallicRoughnessTexture, gs.mrTexture);
                    fillTexture(g.material.normalTexture, gs.normalTexture);
                    fillTexture(g.material.occlusionTexture, gs.occlusionTexture);
                    fillTexture(g.material.emissiveTexture, gs.emissiveTexture);
                    req.geometries.push_back(std::move(g));
                };
                if (gs.instancesValid && !gs.instances.empty()) {
                    for (const engine3d::GeometryDesc& inst : gs.instances) pushGeometry(inst);
                } else {
                    pushGeometry(gs.geometry);
                }
            }
            for (const char* lightPort : {"light1", "light2", "light3", "light4", "light5",
                                          "light6", "light7", "light8"}) {
                const int src = sourceIndex(lightPort);
                if (src < 0) continue;
                const Visual3DNodeState& ls = pool.threeD[static_cast<size_t>(src)];
                if (ls.lightValid) req.lights.push_back(ls.light);
            }
            const int envSrc = sourceIndex("environment");
            if (envSrc >= 0 && envSrc < numNodes) {
                const QImage* envImg = pool.nodeOutputs[static_cast<size_t>(envSrc)];
                if (envImg && !envImg->isNull()) {
                    req.environment.width = envImg->width();
                    req.environment.height = envImg->height();
                    req.environment.stride = static_cast<int>(envImg->bytesPerLine());
                    req.environment.bgra = envImg->constBits();
                }
            }
            const int camSrc = sourceIndex("camera");
            if (camSrc >= 0) {
                const Visual3DNodeState& cs = pool.threeD[static_cast<size_t>(camSrc)];
                if (cs.cameraValid) req.camera = cs.camera;
            }
            QImage& output = pool.slotImages[index];
            if (output.width() != width || output.height() != height ||
                output.format() != QImage::Format_ARGB32_Premultiplied) {
                output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
            }
            output.fill(Qt::transparent);
#if defined(RONA_HAVE_3D)
            // Render both for the live output and for Node Editor card previews (small
            // thumbnail sizes, serialized by the engine's internal render mutex).
            if (core::engine3DEnabled()) {
                std::vector<uint8_t> pixels;
                int ow = 0, oh = 0;
                if (engine3d::render(req, pixels, ow, oh) && ow > 0 && oh > 0 &&
                    pixels.size() >= static_cast<size_t>(ow) * static_cast<size_t>(oh) * 4) {
                    const QImage rendered(pixels.data(), ow, oh, ow * 4,
                                          QImage::Format_ARGB32_Premultiplied);
                    if (ow == width && oh == height) {
                        output = rendered.copy();
                    } else {
                        output = rendered.scaled(width, height, Qt::IgnoreAspectRatio,
                                                 Qt::SmoothTransformation);
                    }
                }
            }
#endif
            pool.nodeOutputs[index] = &output;
            lastVisualPtr = &output;
            continue;
        }

        const QImage* producedPtr = nullptr;
        if (node.type == "particle_life") {
            ParticleLifeParams lp;
            lp.count = std::clamp(
                static_cast<int>(std::lround(evalParam("count", 800.0f))), 80, 1600);
            lp.types = std::clamp(
                static_cast<int>(std::lround(evalParam("types", 5.0f))), 2, 10);
            lp.timeScale = clamp(evalParam("speed", 1.0f), 0.0f, 4.0f);
            lp.damping = clamp(evalParam("damping", 0.88f), 0.5f, 0.99f);
            lp.repulsionRadius = clamp(evalParam("repulsion", 0.03f), 0.005f, 0.08f);
            lp.interactionRadius = clamp(evalParam("interaction", 0.15f), 0.02f, 0.3f);
            lp.densityLimit = clamp(evalParam("density_limit", 6.0f), 0.0f, 8.0f);
            lp.forceScale = clamp(evalParam("force_scale", 2.0f), 0.1f, 4.0f);
            lp.seedValue = clamp(evalParam("seed", 7.0f), 0.0f, 999.0f);
            lp.pointSize = clamp(evalParam("size", 3.0f), 0.5f, 16.0f);
            lp.opacity = clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f);
            lp.glow = clamp(evalParam("glow", 0.55f), 0.0f, 1.0f);
            lp.additive = paramBool(params, "additive", true);
            lp.background = paramColor(params, "background", "#05070B");
            lp.backgroundOpacity = clamp(evalParam("background_opacity", 0.0f), 0.0f, 1.0f);
            const float worldW = static_cast<float>(std::max(1, width)) /
                                 static_cast<float>(std::max(1, height));
            const float worldH = 1.0f;
            const uint64_t key = particleLifeParamKey(lp);
            ParticleLifeSim& sim = pool.particleLifeStates[index];
            const bool needReset =
                !sim.valid || sim.nodeId != node.id || sim.paramKey != key ||
                std::fabs(sim.worldW - worldW) > 0.005f ||
                std::fabs(sim.worldH - worldH) > 0.005f;
            if (needReset) {
                resetParticleLifeSim(sim, node.id, key, lp, worldW, worldH);
                sim.lastTime = time;
            } else {
                advanceParticleLifeSim(sim, lp, worldW, worldH, time);
            }
            QImage& output = pool.slotImages[index];
            renderParticleLifeImage(output, sim, lp, width, height, time);
            producedPtr = &output;
        } else if (node.type == "particle_render") {
            static const ParticleState kEmptyParticleState;
            const ParticleState* inState = inputParticlePtr("in");
            const ParticleState* camState = inputParticlePtr("camera");
            OrbitCameraState cam;
            if (camState && camState->hasCamera) cam = camState->camera;
            else if (inState && inState->hasCamera) cam = inState->camera;
            ParticleRenderParams rp;
            rp.width = width;
            rp.height = height;
            rp.size = evalParam("size", 4.2f);
            rp.opacity = evalParam("opacity", 1.0f);
            rp.glow = evalParam("glow", 0.65f);
            rp.depthFade = evalParam("depth_fade", 0.65f);
            rp.sizeOverLife = evalParam("size_over_life", -0.45f);
            rp.lifetimeFade = evalParam("lifetime_fade", 0.7f);
            rp.frames = evalParam("frames", 1.0f);
            rp.additive = paramBool(params, "additive", true);
            rp.depthSort = paramBool(params, "depth_sort", true);
            rp.useSprite = paramBool(params, "use_sprite", true);
            rp.colorA = paramColor(params, "color_a", "#FFF4D6");
            rp.colorB = paramColor(params, "color_b", "#FFB020");
            rp.colorC = paramColor(params, "color_c", "#FF2D55");
            rp.background = paramColor(params, "background", "#05070B");
            rp.backgroundAlpha = evalParam("background_opacity", 1.0f);
            QImage& output = pool.slotImages[index];
            renderParticleImage(output, inState ? *inState : kEmptyParticleState, cam,
                                inputWiredImagePtr("sprite"),
                                inputWiredImagePtr("gradient"), rp, time);
            producedPtr = &output;
        } else if (node.type == "testcard") {
            pool.externalImages[index] = cachedTestCard(
                width, height, paramColor(params, "line", "#80FFD2"),
                paramColor(params, "background", "#0A0B0C"), paramBool(params, "bars", true),
                paramBool(params, "grid", true), paramBool(params, "circles", true));
            producedPtr = &pool.externalImages[index];
        } else if (node.type == "hypercube") {
            HyperCubeSettings cube;
            cube.rot3dX = evalParam("rot3d_x", 190.0f);
            cube.rot3dY = evalParam("rot3d_y", -70.0f);
            cube.rot3dZ = evalParam("rot3d_z", 160.0f);
            cube.hyperX = evalParam("hyper_x", 180.0f);
            cube.hyperY = evalParam("hyper_y", 490.0f);
            cube.hyperZ = evalParam("hyper_z", 120.0f);
            cube.speed = evalParam("speed", 1.0f);
            cube.distance = evalParam("distance", 4.2f);
            cube.scale = evalParam("scale", 100.0f);
            cube.lineWidth = evalParam("line_width", 2.0f);
            cube.faceAlpha = evalParam("face_alpha", 0.73f);
            cube.glow = evalParam("glow", 0.45f);
            cube.edges = paramBool(params, "edges", true);
            cube.faces = paramBool(params, "faces", true);
            cube.dots = paramBool(params, "dots", false);
            cube.bpmSync = paramBool(params, "bpm_sync", false);
            cube.color = paramColor(params, "color", "#5DFF00");
            cube.backdrop = paramColor(params, "backdrop", "#000000");
            cube.backdropOpacity = evalParam("backdrop_opacity", 0.0f);
            renderHyperCube(cube, time, beat, width, height, &pool.externalImages[index]);
            producedPtr = &pool.externalImages[index];
        } else if (node.type == "text") {
            TypographySettings type;
            type.text = paramString(params, "text", "RONA");
            type.font = paramString(params, "font", rona::platform_sources::kDefaultUiFont);
            type.size = evalParam("size", 140.0f);
            type.weight = evalParam("weight", 700.0f);
            type.tracking = evalParam("tracking", 0.0f);
            type.leading = evalParam("leading", 1.05f);
            const QString align = paramString(params, "align", "center");
            type.align = align == QStringLiteral("left")
                             ? 0
                             : align == QStringLiteral("right") ? 2 : 1;
            type.fill = paramColor(params, "fill", "#FFFFFF");
            static const char* kMotions[] = {"none", "stagger",  "typewriter", "wave",
                                             "jitter", "marquee", "flip",   "orbit"};
            const QString motion = paramString(params, "motion", "none");
            type.motion = 0;
            for (int i = 0; i < 8; ++i)
                if (motion == QLatin1String(kMotions[i])) {
                    type.motion = i;
                    break;
                }
            type.speed = evalParam("speed", 0.6f);
            type.stagger = evalParam("stagger", 0.35f);
            type.amount = evalParam("amount", 40.0f);
            type.bpmSync = paramBool(params, "bpm_sync", false);
            renderTypography(type, time, beat, width, height, &pool.externalImages[index]);
            producedPtr = &pool.externalImages[index];
        } else if (node.type == "particle_morph") {
            ParticleMorphSettings settings;
            settings.count = static_cast<int>(
                std::lround(evalParam("particles", 7000.0f)));
            settings.size = evalParam("size", 2.2f);
            settings.blow = evalParam("blow", 80.0f);
            settings.kick = evalParam("kick", 99.0f);
            settings.gather = evalParam("gather", 33.0f);
            settings.depth = evalParam("depth", 80.0f);
            settings.angle = evalParam("angle", 99.0f);
            settings.nearest =
                paramString(params, "travel", "nearest") != QStringLiteral("new_place");
            settings.speed = evalParam("speed", 0.16f);
            settings.glow = evalParam("glow", 0.45f);
            settings.trackers = paramBool(params, "trackers", true);
            settings.hairline = paramBool(params, "hairline", true);
            settings.planes = paramBool(params, "planes", true);
            settings.lines = paramBool(params, "lines", true);
            settings.ruler = paramBool(params, "ruler", false);
            settings.dense =
                paramString(params, "density", "dense") != QStringLiteral("sparse");
            settings.tint = paramColor(params, "tint", "#FFFFFF");
            settings.backdrop = paramColor(params, "backdrop", "#000000");
            settings.backdropOpacity =
                evalParam("backdrop_opacity", 0.0f);
            settings.seed = static_cast<uint32_t>(
                std::max(0.0f, evalParam("seed", 7.0f)));
            // An unwired port must stay null so the module can use its built-in targets;
            // an empty frame would read as "a picture with nothing in it".
            auto wiredImage = [&](const char* port) -> QImage {
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt == compiled.inputs.end()) return QImage();
                if (nodeIt->second.find(port) == nodeIt->second.end()) return QImage();
                return inputImage(port);
            };
            const auto morphStart = logTiming ? std::chrono::steady_clock::now()
                                              : std::chrono::steady_clock::time_point{};
            renderParticleMorph(settings, wiredImage("a"), wiredImage("b"), time, width, height,
                                &pool.externalImages[index]);
            producedPtr = &pool.externalImages[index];
            if (logTiming) {
                const auto morphEnd = std::chrono::steady_clock::now();
                std::fprintf(stderr, "particle-morph %.1f ms grains=%d\n",
                             std::chrono::duration<double, std::milli>(morphEnd - morphStart)
                                 .count(),
                             settings.count);
            }
        } else if (node.type == "color_map") {
            // Fast single-pass scanline processor directly into `pool.slotImages[index]`
            // (zero temporary `QImage` allocation, zero `QPainter` blit).
            QImage& output = pool.slotImages[index];
            if (output.isNull() || output.width() != width || output.height() != height) {
                output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
            }
            const QImage& src = inputImage("in");
            if (src.isNull() || src.width() != width || src.height() != height ||
                src.format() != QImage::Format_ARGB32_Premultiplied) {
                output.fill(Qt::transparent);
            } else {
                const QString mode = paramString(params, "mode", "gradient_map");
                const QColor shCol = paramColor(params, "shadow_color", "#0A0D14");
                const QColor midCol = paramColor(params, "mid_color", "#B18CFF");
                const QColor hiCol = paramColor(params, "highlight_color", "#80FFD2");
                const QColor keyCol = paramColor(params, "key_color", "#00FF00");
                const float thresh = clamp(evalParam("threshold", 0.35f), 0.0f, 1.0f);
                const float soft = clamp(evalParam("softness", 0.15f), 0.01f, 0.5f);
                const bool inv = paramBool(params, "invert", false);
                const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);

                const bool isLumaKey = (mode == QStringLiteral("luma_key"));
                const bool isChromaKey = (mode == QStringLiteral("chroma_key"));

                if (!isLumaKey && !isChromaKey) {
                    const bool isSolar = (mode == QStringLiteral("solarize"));
                    const bool isDuo = (mode == QStringLiteral("duotone_neon"));
                    std::array<QRgb, 256> lut{};
                    for (int i = 0; i < 256; ++i) {
                        float t = static_cast<float>(i) / 255.0f;
                        if (inv) t = 1.0f - t;
                        if (isSolar) {
                            t = std::fabs(std::sin(t * 3.14159265f * (1.5f + thresh * 3.0f)));
                        }
                        int r = 0, g = 0, b = 0;
                        if (isDuo) {
                            r = static_cast<int>(shCol.red() + (hiCol.red() - shCol.red()) * t);
                            g = static_cast<int>(shCol.green() + (hiCol.green() - shCol.green()) * t);
                            b = static_cast<int>(shCol.blue() + (hiCol.blue() - shCol.blue()) * t);
                        } else if (t < 0.5f) {
                            const float u = t * 2.0f;
                            r = static_cast<int>(shCol.red() + (midCol.red() - shCol.red()) * u);
                            g = static_cast<int>(shCol.green() + (midCol.green() - shCol.green()) * u);
                            b = static_cast<int>(shCol.blue() + (midCol.blue() - shCol.blue()) * u);
                        } else {
                            const float u = (t - 0.5f) * 2.0f;
                            r = static_cast<int>(midCol.red() + (hiCol.red() - midCol.red()) * u);
                            g = static_cast<int>(midCol.green() + (hiCol.green() - midCol.green()) * u);
                            b = static_cast<int>(midCol.blue() + (hiCol.blue() - midCol.blue()) * u);
                        }
                        lut[static_cast<size_t>(i)] = qRgb(r, g, b);
                    }

                    const int mix256 = std::clamp(static_cast<int>(std::lround(mix * 256.0f)), 0, 256);
                    const int invMix256 = 256 - mix256;
                    for (int y = 0; y < height; ++y) {
                        const QRgb* inScan = reinterpret_cast<const QRgb*>(src.constScanLine(y));
                        QRgb* outScan = reinterpret_cast<QRgb*>(output.scanLine(y));
                        for (int x = 0; x < width; ++x) {
                            const QRgb px = inScan[x];
                            const int a = qAlpha(px);
                            if (a == 0) {
                                outScan[x] = 0;
                                continue;
                            }
                            const int pr = (a == 255) ? qRed(px) : (qRed(px) * 255) / a;
                            const int pg = (a == 255) ? qGreen(px) : (qGreen(px) * 255) / a;
                            const int pb = (a == 255) ? qBlue(px) : (qBlue(px) * 255) / a;
                            const int luma = std::clamp((77 * pr + 150 * pg + 29 * pb) >> 8, 0, 255);
                            const QRgb mapped = lut[static_cast<size_t>(luma)];
                            const int nr = (pr * invMix256 + qRed(mapped) * mix256) >> 8;
                            const int ng = (pg * invMix256 + qGreen(mapped) * mix256) >> 8;
                            const int nb = (pb * invMix256 + qBlue(mapped) * mix256) >> 8;
                            outScan[x] = (a == 255)
                                             ? qRgba(nr, ng, nb, 255)
                                             : qRgba((nr * a) / 255, (ng * a) / 255, (nb * a) / 255, a);
                        }
                    }
                } else {
                    const float kr = keyCol.redF(), kg = keyCol.greenF(), kb = keyCol.blueF();
                    const float invSoft = 1.0f / soft;
                    for (int y = 0; y < height; ++y) {
                        const QRgb* inScan = reinterpret_cast<const QRgb*>(src.constScanLine(y));
                        QRgb* outScan = reinterpret_cast<QRgb*>(output.scanLine(y));
                        for (int x = 0; x < width; ++x) {
                            const QRgb px = inScan[x];
                            const int a = qAlpha(px);
                            if (a == 0) {
                                outScan[x] = 0;
                                continue;
                            }
                            const int pr = (a == 255) ? qRed(px) : (qRed(px) * 255) / a;
                            const int pg = (a == 255) ? qGreen(px) : (qGreen(px) * 255) / a;
                            const int pb = (a == 255) ? qBlue(px) : (qBlue(px) * 255) / a;
                            float metric = 0.0f;
                            if (isLumaKey) {
                                const int luma = (77 * pr + 150 * pg + 29 * pb) >> 8;
                                metric = static_cast<float>(luma) * (1.0f / 255.0f);
                            } else {
                                const float dr = pr * (1.0f / 255.0f) - kr;
                                const float dg = pg * (1.0f / 255.0f) - kg;
                                const float db = pb * (1.0f / 255.0f) - kb;
                                metric = std::sqrt(dr * dr + dg * dg + db * db) * 0.58f;
                            }
                            float mask = std::clamp((metric - thresh) * invSoft, 0.0f, 1.0f);
                            if (inv) mask = 1.0f - mask;
                            mask = (1.0f - mix) + mask * mix;
                            const int na = static_cast<int>(a * mask);
                            outScan[x] = qRgba((pr * na) / 255, (pg * na) / 255, (pb * na) / 255, na);
                        }
                    }
                }
            }
            producedPtr = &output;
        } else if (node.type == "comic_ink") {
            QImage& output = pool.slotImages[index];
            const QImage& src = inputImage("in");
            renderComicInkNode(
                src, output, pool.subGrids[index], width, height,
                paramString(params, "mode", "comic_ink"),
                clamp(evalParam("amount", 0.85f), 0.0f, 1.0f),
                std::clamp(static_cast<int>(std::lround(evalParam("posterize", 4.0f))), 2, 8),
                clamp(evalParam("ink", 0.75f), 0.0f, 1.0f),
                clamp(evalParam("edge_width", 1.5f), 0.5f, 6.0f),
                clamp(evalParam("halftone", 0.55f), 0.0f, 1.0f),
                clamp(evalParam("dot_size", 7.0f), 3.0f, 24.0f),
                std::clamp(static_cast<int>(std::lround(evalParam("misregistration", 4.0f))), 0, 20),
                paramColor(params, "ink_color", "#08080A"),
                paramColor(params, "rim_color", "#FF2E93"),
                paramColor(params, "tint_a", "#120A2A"),
                paramColor(params, "tint_b", "#FFE600"),
                clamp(evalParam("threshold", 0.22f), 0.0f, 0.6f));
            producedPtr = &output;
        } else if (node.type == "drop_shadow") {
            QImage& output = pool.slotImages[index];
            const QImage& src = inputImage("in");
            if (src.isNull() || src.width() != width || src.height() != height ||
                src.format() != QImage::Format_ARGB32_Premultiplied) {
                if (output.isNull() || output.width() != width || output.height() != height)
                    output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
                output.fill(Qt::transparent);
            } else {
                renderDropShadowNode(
                    src, output, pool.shadowScratchA, pool.shadowScratchB,
                    evalParam("offset_x", 3.0f) * 0.01f * static_cast<float>(width),
                    evalParam("offset_y", 4.0f) * 0.01f * static_cast<float>(height),
                    std::max(0.0f, evalParam("blur", 4.0f)) * 0.01f *
                        static_cast<float>(std::min(width, height)),
                    clamp(evalParam("opacity", 0.65f), 0.0f, 1.0f),
                    clamp(evalParam("red", 0.0f), 0.0f, 1.0f),
                    clamp(evalParam("green", 0.0f), 0.0f, 1.0f),
                    clamp(evalParam("blue", 0.0f), 0.0f, 1.0f));
            }
            producedPtr = &output;
        } else {
            QImage& output = pool.slotImages[index];
            if (output.isNull() || output.width() != width || output.height() != height) {
                output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
            }
            const bool strobeOpaqueBackground =
                node.type == "strobe" &&
                clamp(evalParam("background_opacity", 1.0f), 0.0f, 1.0f) >= 0.999f;
            if (node.type != "solid" && node.type != "gradient" &&
                node.type != "checker" && node.type != "color_field" &&
                node.type != "strobe") {
                output.fill(Qt::transparent);
            } else if (node.type == "strobe" && !strobeOpaqueBackground) {
                output.fill(Qt::transparent);
            }
            QPainter painter(&output);
            painter.setRenderHint(QPainter::Antialiasing, true);

            if (spec && spec->renderer == "grid") {
                // Declarative add-on visual source: procedural grid (Source Grid).
                const double cells = clamp(evalParam("cells", 8.0f), 2.0f, 64.0f);
                const double minDim = static_cast<double>(std::min(width, height));
                const double cell = std::max(4.0, minDim / cells);
                const double unit = std::max(1.0, minDim / 540.0);
                const double lineW =
                    std::max(1.0, clamp(evalParam("line_width", 2.0f), 0.5f, 32.0f) * unit);
                const double speed = evalParam("speed", 0.25f);
                const double offset = evalParam("offset", 0.0f);
                const double scrollX =
                    std::fmod((offset + time * speed) * cell, cell);
                const double scrollY =
                    std::fmod((offset + time * speed) * cell, cell);
                const QColor background = paramColor(params, "background", "#080B0F");
                const QColor lineColor = paramColor(params, "line_color", "#80FFD2");
                const QColor accent = paramColor(params, "accent", "#FF9F0A");
                painter.fillRect(output.rect(), background);
                const int cols = static_cast<int>(std::ceil(width / cell)) + 3;
                const int rows = static_cast<int>(std::ceil(height / cell)) + 3;
                for (int c = -1; c < cols; ++c) {
                    const double x = c * cell - scrollX;
                    const bool major = ((c % 4) + 4) % 4 == 0;
                    QColor penColor = major ? accent : lineColor;
                    penColor.setAlphaF(major ? 0.85f : 0.55f);
                    QPen pen(penColor, major ? lineW * 1.35 : lineW);
                    painter.setPen(pen);
                    painter.drawLine(QPointF(x, 0.0), QPointF(x, height));
                }
                for (int r = -1; r < rows; ++r) {
                    const double y = r * cell - scrollY;
                    const bool major = ((r % 4) + 4) % 4 == 0;
                    QColor penColor = major ? accent : lineColor;
                    penColor.setAlphaF(major ? 0.85f : 0.55f);
                    QPen pen(penColor, major ? lineW * 1.35 : lineW);
                    painter.setPen(pen);
                    painter.drawLine(QPointF(0.0, y), QPointF(width, y));
                }
            } else if (node.type == "solid") {
                painter.fillRect(output.rect(), paramColor(params, "color", "#80FFD2"));
            } else if (node.type == "color_field") {
                const QString mode = paramString(params, "mode", "solid");
                if (mode == QStringLiteral("gradient")) {
                    const double angle = evalParam("angle", 0.0f) * 3.14159265358979 / 180.0;
                    const double dx = std::cos(angle) * width * 0.5;
                    const double dy = std::sin(angle) * height * 0.5;
                    QLinearGradient gradient(width * 0.5 - dx, height * 0.5 - dy,
                                             width * 0.5 + dx, height * 0.5 + dy);
                    gradient.setColorAt(0.0, paramColor(params, "color_a", "#101314"));
                    gradient.setColorAt(1.0, paramColor(params, "color_b", "#80FFD2"));
                    painter.fillRect(output.rect(), gradient);
                } else if (mode == QStringLiteral("checker")) {
                    const double cells = clamp(evalParam("cells", 8.0f), 2.0f, 64.0f);
                    const double cell = std::max(4.0, std::min(width, height) / cells);
                    const double scroll =
                        evalParam("offset", 0.0f) * cell +
                        std::fmod(time * evalParam("speed", 0.0f) * cell, cell * 2.0);
                    const QColor a = paramColor(params, "color_a", "#0E1012");
                    const QColor b = paramColor(params, "color_b", "#80FFD2");
                    const int cols = static_cast<int>(std::ceil(width / cell)) + 2;
                    const int rows = static_cast<int>(std::ceil(height / cell)) + 2;
                    const int startCol = static_cast<int>(std::floor(-scroll / cell)) - 1;
                    for (int row = 0; row < rows; ++row) {
                        for (int col = 0; col < cols; ++col) {
                            const int cx = startCol + col;
                            const QColor& color = ((cx - 1 + row) & 1) ? b : a;
                            painter.fillRect(QRectF(cx * cell + scroll, (row - 1) * cell,
                                                    cell + 1.0, cell + 1.0),
                                             color);
                        }
                    }
                } else {
                    painter.fillRect(output.rect(), paramColor(params, "color", "#80FFD2"));
                }
            } else if (node.type == "gradient") {
                const double angle = evalParam("angle", 0.0f) * 3.14159265358979 / 180.0;
                const double dx = std::cos(angle) * width * 0.5;
                const double dy = std::sin(angle) * height * 0.5;
                QLinearGradient gradient(width * 0.5 - dx, height * 0.5 - dy,
                                         width * 0.5 + dx, height * 0.5 + dy);
                gradient.setColorAt(0.0, paramColor(params, "color_a", "#101314"));
                gradient.setColorAt(1.0, paramColor(params, "color_b", "#80FFD2"));
                painter.fillRect(output.rect(), gradient);
            } else if (node.type == "noise") {
                const float scale = clamp(evalParam("scale", 1.0f), 0.05f, 8.0f);
                const float speed = evalParam("speed", 0.2f);
                const int tileSize = std::max(8, static_cast<int>(256.0f * scale));
                const double offset =
                    std::fmod(time * speed * 60.0, static_cast<double>(tileSize));
                const QColor tint = paramColor(params, "tint", "#FFFFFF");
                if (!noiseTile.isNull()) {
                    QBrush brush(noiseTile);
                    brush.setTransform(QTransform::fromTranslate(-offset, -offset));
                    painter.fillRect(output.rect(), brush);
                    if (tint != QColor("#FFFFFF")) {
                        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                        painter.fillRect(output.rect(), tint);
                    }
                }
            } else if (node.type == "shape") {
                paintVectorShape(painter, index, params, spec, 0.0, 0.0, 1.0, 1.0, 0.0);
            } else if (node.type == "transform") {
                const double masterScale =
                    clamp(evalParam("scale", 100.0f), 0.0f, 400.0f) / 100.0;
                const bool hasAxisScale =
                    node.params.is_object() &&
                    (node.params.contains("scale_x") || node.params.contains("scale_y"));
                // `scale` is a uniform master multiplier; `scale_x`/`scale_y` are absolute
                // per-axis scales. Nodes without axis params use `scale` as absolute.
                const double scaleX =
                    hasAxisScale
                        ? clamp(evalParam("scale_x", 100.0f), 0.0f, 400.0f) / 100.0 *
                              masterScale
                        : masterScale;
                const double scaleY =
                    hasAxisScale
                        ? clamp(evalParam("scale_y", 100.0f), 0.0f, 400.0f) / 100.0 *
                              masterScale
                        : masterScale;
                const double posX = evalParam("pos_x", 0.0f) * width / 100.0;
                const double posY = evalParam("pos_y", 0.0f) * height / 100.0;
                const double rotation = evalParam("rotation", 0.0f);
                const double anchorX =
                    static_cast<double>(clamp(evalParam("anchor_x", 0.0f), -1.0f, 1.0f));
                const double anchorY =
                    static_cast<double>(clamp(evalParam("anchor_y", 0.0f), -1.0f, 1.0f));
                const bool centeredAnchor =
                    std::fabs(anchorX) < 1e-4 && std::fabs(anchorY) < 1e-4;

                // If the upstream node is a vector Shape or Pattern, render it directly in
                // vector space with (posX, posY, scale, rotation) so scaling/rotating never
                // crops against an intermediate bitmap frame boundary!
                bool handledVector = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (centeredAnchor && nodeIt != compiled.inputs.end()) {
                    const auto cableIt = nodeIt->second.find("in");
                    if (cableIt != nodeIt->second.end() && cableIt->second < numNodes) {
                        const size_t srcIdx = cableIt->second;
                        const core::NodeGraphNode& srcNode = graph.nodes[srcIdx];
                        const NodeTypeSpec* srcSpec = pool.nodeSpecs[srcIdx];
                        if (srcNode.type == "shape") {
                            paintVectorShape(painter, srcIdx, srcNode.params, srcSpec, posX, posY,
                                             scaleX, scaleY, rotation);
                            handledVector = true;
                        } else if (srcNode.type == "pattern") {
                            paintVectorPattern(painter, output.rect(), srcIdx, srcNode.params,
                                               srcSpec, posX, posY, scaleX, scaleY, rotation);
                            handledVector = true;
                        }
                    }
                }
                if (!handledVector) {
                    const QImage& input = inputImage("in");
                    if (!input.isNull()) {
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        const double sx = static_cast<double>(clipXform.scaleX) * scaleX;
                        const double sy = static_cast<double>(clipXform.scaleY) * scaleY;
                        const double outW = std::fabs(sx) * width;
                        const double outH = std::fabs(sy) * height;
                        // Anchor sits on the matching corner/edge of the scaled rect and is
                        // also the rotation pivot, matching the clip item transform.
                        const double pivotX = width * 0.5 +
                                              static_cast<double>(clipXform.posXNorm) * width +
                                              posX + anchorX * outW * 0.5;
                        const double pivotY = height * 0.5 +
                                              static_cast<double>(clipXform.posYNorm) * height +
                                              posY + anchorY * outH * 0.5;
                        const double anchorInX = (anchorX + 1.0) * 0.5 * width;
                        const double anchorInY = (anchorY + 1.0) * 0.5 * height;
                        painter.translate(pivotX, pivotY);
                        painter.rotate(static_cast<double>(clipXform.rotationDeg) + rotation);
                        painter.scale(sx, sy);
                        painter.translate(-anchorInX, -anchorInY);
                        painter.drawImage(0, 0, input);
                    }
                }
            } else if (node.type == "bright_contrast") {
                const QImage& input = inputImage("in");
                if (!input.isNull()) {
                    const QImage src = input.convertToFormat(QImage::Format_ARGB32);
                    const float brightness = evalParam("brightness", 0.0f);
                    const float contrast = evalParam("contrast", 1.0f);
                    const float saturation = evalParam("saturation", 1.0f);
                    const float hueShift = evalParam("hue", 0.0f) / 360.0f;
                    for (int y = 0; y < height; ++y) {
                        const QRgb* in = reinterpret_cast<const QRgb*>(src.constScanLine(
                            std::min(y, src.height() - 1)));
                        QRgb* out = reinterpret_cast<QRgb*>(output.scanLine(y));
                        for (int x = 0; x < width; ++x) {
                            const QColor color = QColor::fromRgb(in[std::min(x, src.width() - 1)]);
                            float h = 0.0f, s = 0.0f, v = 0.0f, a = 0.0f;
                            color.getHsvF(&h, &s, &v, &a);
                            h = std::fmod(h + hueShift + 1.0, 1.0);
                            s = std::clamp(s * static_cast<qreal>(saturation), 0.0, 1.0);
                            v = std::clamp((v - 0.5) * static_cast<qreal>(contrast) + 0.5 +
                                               static_cast<qreal>(brightness),
                                           0.0, 1.0);
                            out[x] = QColor::fromHsvF(h, s, v, a).rgba();
                        }
                    }
                }
            } else if (node.type == "colorize") {
                const QImage& input = inputImage("in");
                if (!input.isNull()) {
                    const QImage src = input.convertToFormat(QImage::Format_ARGB32);
                    const QColor tint = paramColor(params, "color", "#80FFD2");
                    const float amount = clamp(evalParam("amount", 0.65f), 0.0f, 1.0f);
                    const float brightness = clamp(evalParam("brightness", 1.0f), 0.0f, 2.0f);
                    const float tr = tint.redF() * brightness;
                    const float tg = tint.greenF() * brightness;
                    const float tb = tint.blueF() * brightness;
                    for (int y = 0; y < height; ++y) {
                        const QRgb* in = reinterpret_cast<const QRgb*>(src.constScanLine(
                            std::min(y, src.height() - 1)));
                        QRgb* out = reinterpret_cast<QRgb*>(output.scanLine(y));
                        for (int x = 0; x < width; ++x) {
                            const QRgb px = in[std::min(x, src.width() - 1)];
                            const float luma = (qRed(px) * 0.299f + qGreen(px) * 0.587f +
                                                qBlue(px) * 0.114f) / 255.0f;
                            const float r = std::clamp((1.0f - amount) * qRed(px) / 255.0f +
                                                           amount * luma * tr,
                                                       0.0f, 1.0f);
                            const float g = std::clamp((1.0f - amount) * qGreen(px) / 255.0f +
                                                           amount * luma * tg,
                                                       0.0f, 1.0f);
                            const float b = std::clamp((1.0f - amount) * qBlue(px) / 255.0f +
                                                           amount * luma * tb,
                                                       0.0f, 1.0f);
                            out[x] = qRgba(static_cast<int>(r * 255.0f), static_cast<int>(g * 255.0f),
                                           static_cast<int>(b * 255.0f), qAlpha(px));
                        }
                    }
                }
            } else if (node.type == "blend") {
                const QImage& a = inputImage("a");
                const QImage& b = inputImage("b");
                const QImage* maskPtr = inputImagePtr("mask");
                const bool hasMaskTexture = maskPtr && maskPtr != &pool.emptyImage &&
                                            !maskPtr->isNull() && maskPtr->width() > 0;
                const QString maskShape = paramString(params, "mask_shape", "none");
                const bool hasShape = maskShape != QStringLiteral("none");
                const bool maskActive = hasShape || hasMaskTexture;
                const QString maskScope = paramString(params, "mask_scope", "output");
                const bool maskOutput = maskActive && maskScope == QStringLiteral("output");
                const bool maskBlend = maskActive && !maskOutput;

                QImage maskTex;
                bool maskUseAlpha = false;
                bool maskStretch = true;
                bool maskContain = false;
                double maskScale = 1.0;
                double maskOffX = 0.0;
                double maskOffY = 0.0;
                const uchar* maskBits = nullptr;
                qsizetype maskBpl = 0;
                int maskW = 0;
                int maskH = 0;
                if (hasMaskTexture) {
                    maskTex = maskPtr->convertToFormat(QImage::Format_ARGB32);
                    maskW = maskTex.width();
                    maskH = maskTex.height();
                    const QString channel = paramString(params, "mask_channel", "auto");
                    if (channel == QStringLiteral("alpha")) {
                        maskUseAlpha = true;
                    } else if (channel == QStringLiteral("auto")) {
                        // Real transparency (shape / PNG alpha) uses alpha; an opaque
                        // grayscale image is read as a luminance mask.
                        bool anyTransparent = false;
                        const uchar* bits = maskTex.constBits();
                        const qsizetype bpl = maskTex.bytesPerLine();
                        for (int sy = 0; sy < maskH && !anyTransparent; ++sy) {
                            const QRgb* line = reinterpret_cast<const QRgb*>(bits + sy * bpl);
                            for (int sx = 0; sx < maskW; ++sx) {
                                if (qAlpha(line[sx]) != 255) {
                                    anyTransparent = true;
                                    break;
                                }
                            }
                        }
                        maskUseAlpha = anyTransparent;
                    }
                    const QString fit = paramString(params, "mask_fit", "stretch");
                    if (fit == QStringLiteral("cover")) {
                        maskStretch = false;
                        maskScale = std::max(static_cast<double>(width) / maskW,
                                             static_cast<double>(height) / maskH);
                        maskOffX = (width - maskW * maskScale) * 0.5;
                        maskOffY = (height - maskH * maskScale) * 0.5;
                    } else if (fit == QStringLiteral("contain")) {
                        maskStretch = false;
                        maskContain = true;
                        maskScale = std::min(static_cast<double>(width) / maskW,
                                             static_cast<double>(height) / maskH);
                        maskOffX = (width - maskW * maskScale) * 0.5;
                        maskOffY = (height - maskH * maskScale) * 0.5;
                    }
                    maskBits = maskTex.constBits();
                    maskBpl = maskTex.bytesPerLine();
                }

                const double cx = width * 0.5 + evalParam("mask_x", 0.0f) / 100.0 * width;
                const double cy = height * 0.5 + evalParam("mask_y", 0.0f) / 100.0 * height;
                const double sizeNorm =
                    std::clamp(static_cast<double>(evalParam("mask_size", 50.0f)), 0.0, 200.0) /
                    100.0;
                const double feather =
                    std::clamp(static_cast<double>(evalParam("mask_feather", 20.0f)), 0.0, 100.0) /
                    100.0;
                const double angle =
                    evalParam("mask_angle", 0.0f) * 3.14159265358979 / 180.0;
                const bool invert = paramBool(params, "mask_invert", false);
                const double minDim = static_cast<double>(std::min(width, height));
                const double circleR = std::max(0.5, 0.5 * minDim * sizeNorm);
                const double rectHalfW =
                    std::max(0.5, 0.5 * static_cast<double>(width) * sizeNorm);
                const double rectHalfH =
                    std::max(0.5, 0.5 * static_cast<double>(height) * sizeNorm);
                const double linearBand = std::max(
                    0.5, 0.5 * static_cast<double>(std::max(width, height)) * sizeNorm *
                             std::max(feather, 1e-4));
                const double cosA = std::cos(angle);
                const double sinA = std::sin(angle);

                auto maskValueAt = [&](int px, int py) -> double {
                    double m = 1.0;
                    if (hasShape) {
                        if (sizeNorm <= 1e-4) {
                            m = 0.0;
                        } else {
                            const double fx = px + 0.5;
                            const double fy = py + 0.5;
                            if (maskShape == QStringLiteral("circle")) {
                                const double dx = (fx - cx) / circleR;
                                const double dy = (fy - cy) / circleR;
                                const double d = 1.0 - std::sqrt(dx * dx + dy * dy);
                                if (feather <= 1e-4) {
                                    m = d >= 0.0 ? 1.0 : 0.0;
                                } else {
                                    const double t = std::clamp(d / feather, 0.0, 1.0);
                                    m = t * t * (3.0 - 2.0 * t);
                                }
                            } else if (maskShape == QStringLiteral("rect")) {
                                const double dx = std::fabs(fx - cx) / rectHalfW;
                                const double dy = std::fabs(fy - cy) / rectHalfH;
                                const double d = 1.0 - std::max(dx, dy);
                                if (feather <= 1e-4) {
                                    m = d >= 0.0 ? 1.0 : 0.0;
                                } else {
                                    const double t = std::clamp(d / feather, 0.0, 1.0);
                                    m = t * t * (3.0 - 2.0 * t);
                                }
                            } else { // linear directional gradient / wipe
                                const double proj = (fx - cx) * cosA + (fy - cy) * sinA;
                                if (feather <= 1e-4) {
                                    m = proj >= 0.0 ? 1.0 : 0.0;
                                } else {
                                    const double t =
                                        std::clamp(0.5 + proj / (2.0 * linearBand), 0.0, 1.0);
                                    m = t * t * (3.0 - 2.0 * t);
                                }
                            }
                        }
                    }
                    if (hasMaskTexture) {
                        double fx = 0.0;
                        double fy = 0.0;
                        bool valid = true;
                        if (maskStretch) {
                            fx = (px + 0.5) / width * maskW;
                            fy = (py + 0.5) / height * maskH;
                        } else {
                            const double dx = (px + 0.5) - maskOffX;
                            const double dy = (py + 0.5) - maskOffY;
                            if (maskContain &&
                                (dx < 0.0 || dy < 0.0 || dx >= maskW * maskScale ||
                                 dy >= maskH * maskScale)) {
                                valid = false;
                            } else {
                                fx = dx / maskScale;
                                fy = dy / maskScale;
                            }
                        }
                        double tm = 0.0;
                        if (valid) {
                            const int mx = std::clamp(static_cast<int>(std::floor(fx)), 0,
                                                      maskW - 1);
                            const int my = std::clamp(static_cast<int>(std::floor(fy)), 0,
                                                      maskH - 1);
                            const QRgb mp =
                                reinterpret_cast<const QRgb*>(maskBits + my * maskBpl)[mx];
                            if (maskUseAlpha) {
                                tm = qAlpha(mp) / 255.0;
                            } else {
                                tm = (0.2126 * qRed(mp) + 0.7152 * qGreen(mp) +
                                      0.0722 * qBlue(mp)) /
                                     255.0;
                            }
                        }
                        m *= tm;
                    }
                    if (invert) m = 1.0 - m;
                    return std::clamp(m, 0.0, 1.0);
                };

                if (!a.isNull()) painter.drawImage(0, 0, a);
                if (!b.isNull()) {
                    const QImage* drawB = &b;
                    QImage maskedB;
                    if (maskBlend) {
                        const QImage srcB =
                            b.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                        maskedB = QImage(b.width(), b.height(),
                                         QImage::Format_ARGB32_Premultiplied);
                        for (int y = 0; y < maskedB.height(); ++y) {
                            const QRgb* in =
                                reinterpret_cast<const QRgb*>(srcB.constScanLine(y));
                            QRgb* out = reinterpret_cast<QRgb*>(maskedB.scanLine(y));
                            for (int x = 0; x < maskedB.width(); ++x) {
                                const double m = maskValueAt(x, y);
                                const QRgb px = in[x];
                                out[x] = qRgba(
                                    static_cast<int>(std::lround(qRed(px) * m)),
                                    static_cast<int>(std::lround(qGreen(px) * m)),
                                    static_cast<int>(std::lround(qBlue(px) * m)),
                                    static_cast<int>(std::lround(qAlpha(px) * m)));
                            }
                        }
                        drawB = &maskedB;
                    }
                    const QString mode = paramString(params, "mode", "normal");
                    if (mode == QStringLiteral("add"))
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    else if (mode == QStringLiteral("screen"))
                        painter.setCompositionMode(QPainter::CompositionMode_Screen);
                    else if (mode == QStringLiteral("multiply"))
                        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                    painter.setOpacity(clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f));
                    painter.drawImage(0, 0, *drawB);
                }
                if (maskOutput && (!a.isNull() || !b.isNull())) {
                    // Mask the finished blend result (a + b). Outside the mask stays transparent.
                    painter.end();
                    for (int y = 0; y < output.height(); ++y) {
                        QRgb* line = reinterpret_cast<QRgb*>(output.scanLine(y));
                        for (int x = 0; x < output.width(); ++x) {
                            const double m = maskValueAt(x, y);
                            if (m >= 0.99999) continue;
                            const QRgb px = line[x];
                            line[x] = qRgba(
                                static_cast<int>(std::lround(qRed(px) * m)),
                                static_cast<int>(std::lround(qGreen(px) * m)),
                                static_cast<int>(std::lround(qBlue(px) * m)),
                                static_cast<int>(std::lround(qAlpha(px) * m)));
                        }
                    }
                }
            } else if (node.type == "image") {
                const QString path = node.data.is_object()
                                         ? QString::fromStdString(
                                               node.data.value("path", std::string()))
                                         : QString();
                const QImage picture = cachedPicture(path);
                if (!picture.isNull()) {
                    const QString fit = paramString(params, "fit", "cover");
                    QRectF target(0, 0, width, height);
                    if (fit != QStringLiteral("stretch")) {
                        const double sx = static_cast<double>(width) / picture.width();
                        const double sy = static_cast<double>(height) / picture.height();
                        const double scale = fit == QStringLiteral("contain")
                                                 ? std::min(sx, sy)
                                                 : std::max(sx, sy);
                        const double w = picture.width() * scale;
                        const double h = picture.height() * scale;
                        target = QRectF((width - w) * 0.5, (height - h) * 0.5, w, h);
                    }
                    painter.setClipRect(output.rect());
                    painter.drawImage(target, picture);
                    painter.setClipping(false);
                }
            } else if (node.type == "media.video" || node.type == "media_clip") {
                const QString asset = nodeVideoAssetPath(node);
                if (!asset.isEmpty()) {
                    // Timeline cable: media.audio.timeline -> media.video.timeline. Only a
                    // live NodeGraphSource clip (pool.clipId != 0) can resolve transport.
                    uint32_t driverNodeId = 0;
                    if (pool.clipId != 0 && step.inputs) {
                        const auto timelineIt = step.inputs->find("timeline");
                        if (timelineIt != step.inputs->end() && timelineIt->second < numNodes &&
                            graph.nodes[timelineIt->second].type == "media.audio")
                            driverNodeId = graph.nodes[timelineIt->second].id;
                    }
                    const uint64_t transportKey =
                        driverNodeId != 0 ? ((pool.clipId << 32) | driverNodeId) : 0;
                    const std::string feedKey =
                        transportKey != 0
                            ? asset.toStdString() + "|" + std::to_string(transportKey)
                            : asset.toStdString();
                    auto& feed = pool.videoFeeds[feedKey];
                    if (!feed) feed = acquireNodeVideoFeed(asset.toStdString(), transportKey);
                    QImage picture;
                    if (transportKey != 0) {
                        rona::render::MediaTransport transport;
                        if (rona::render::lookupMediaTransport(transportKey, transport)) {
                            if (std::getenv("RONA_TIMELINE_DEBUG")) {
                                static int debugTick = 0;
                                if ((debugTick++ % 60) == 0)
                                    std::fprintf(stderr,
                                                 "rona-nodes: media.video node=%u key=%llu "
                                                 "source=%.3f timeline=%.3f beat=%.2f playing=%d\n",
                                                 node.id,
                                                 static_cast<unsigned long long>(transportKey),
                                                 transport.sourceSeconds,
                                                 transport.timelineSeconds, transport.beat,
                                                 transport.playing ? 1 : 0);
                            }
                            picture = feed->frameAt(transport.sourceSeconds, transport.playing,
                                                    transport.generation);
                        } else {
                            picture = feed->latest();
                        }
                    } else {
                        // No timeline cable: switch the feed back to its local free-running
                        // loop (a feed that was timeline-driven must not stay parked on the
                        // last transported frame).
                        feed->setFreeRunning();
                        picture = feed->latest();
                    }
                    if (!picture.isNull()) {
                        // Honour the clip's Resize mode / explicit box when this graph is
                        // rendered by node visuals (same rules as core::clipBaseSize):
                        // 0 Fill (cover), 1 Fit (contain), 2 Stretch, 3 Original.
                        const int resizeMode = std::clamp(
                            static_cast<int>(std::lround(
                                paramFloat(params, "resize_mode", 1.0f))),
                            0, 3);
                        const double boxW =
                            std::max(0.0, static_cast<double>(paramFloat(params, "box_width", 0.0f)));
                        const double boxH =
                            std::max(0.0, static_cast<double>(paramFloat(params, "box_height", 0.0f)));
                        const double pw = static_cast<double>(picture.width());
                        const double ph = static_cast<double>(picture.height());
                        double w = 0.0;
                        double h = 0.0;
                        if (boxW > 0.0 || boxH > 0.0) {
                            w = boxW;
                            h = boxH;
                            if (w <= 0.0) w = h * pw / ph;
                            else if (h <= 0.0) h = w * ph / pw;
                        } else if (resizeMode == 2) { // Stretch
                            w = static_cast<double>(width);
                            h = static_cast<double>(height);
                        } else if (resizeMode == 3) { // Original (1:1 source pixels)
                            w = pw;
                            h = ph;
                        } else {
                            const double sx = static_cast<double>(width) / pw;
                            const double sy = static_cast<double>(height) / ph;
                            const double scale = resizeMode == 0 ? std::max(sx, sy)
                                                                 : std::min(sx, sy);
                            w = pw * scale;
                            h = ph * scale;
                        }
                        const QRectF target((width - w) * 0.5, (height - h) * 0.5, w, h);
                        painter.setClipRect(output.rect());
                        painter.drawImage(target, picture);
                        painter.setClipping(false);
                    }
                }
            } else if (node.type == "animation_transform") {
                const QImage& input = inputImage("in");
                if (!input.isNull()) {
                    core::NodeAnimation animation;
                    if (node.data.is_object()) {
                        const auto animIt = node.data.find("animation");
                        if (animIt != node.data.end() && animIt->is_object())
                            animation = core::nodeAnimationFromJson(*animIt);
                    }
                    const bool animated = core::nodeAnimationActive(animation);
                    const core::NodeAnimationValues anim =
                        animated ? core::evaluateNodeAnimation(animation, time)
                                 : core::NodeAnimationValues{};
                    // Property sliders are the fallback pose. Once a property has a keyframe
                    // track, that track overrides the slider for the property (absolute
                    // values, not offsets) so editing keyframes matches what the sliders show.
                    const bool keyedX = core::nodeAnimationHasTrack(animation, "x");
                    const bool keyedY = core::nodeAnimationHasTrack(animation, "y");
                    const bool keyedScale = core::nodeAnimationHasTrack(animation, "scale");
                    const bool keyedRotation = core::nodeAnimationHasTrack(animation, "rotation");
                    const bool keyedOpacity = core::nodeAnimationHasTrack(animation, "opacity");
                    const double posX =
                        keyedX ? anim.x : static_cast<double>(evalParam("pos_x", 0.0f));
                    const double posY =
                        keyedY ? anim.y : static_cast<double>(evalParam("pos_y", 0.0f));
                    const double scalePct = std::clamp(
                        keyedScale ? anim.scale
                                   : static_cast<double>(evalParam("scale", 100.0f)),
                        0.0, 800.0);
                    const double rotation =
                        keyedRotation
                            ? anim.rotation
                            : static_cast<double>(evalParam("rotation", 0.0f));
                    const float baseOpacity = clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f);
                    const float opacity =
                        keyedOpacity ? clamp(static_cast<float>(anim.opacity / 100.0), 0.0f,
                                             1.0f)
                                     : baseOpacity;
                    const bool hasTransform =
                        std::fabs(posX) > 1e-4 || std::fabs(posY) > 1e-4 ||
                        std::fabs(rotation) > 1e-4 || std::fabs(scalePct - 100.0) > 1e-4;
                    if (hasTransform) {
                        const double tx = posX / 100.0 * width;
                        const double ty = posY / 100.0 * height;
                        const double sc = std::clamp(scalePct / 100.0, 0.0, 8.0);
                        painter.save();
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        painter.setOpacity(opacity);
                        painter.translate(width * 0.5 + tx, height * 0.5 + ty);
                        if (std::fabs(rotation) > 1e-4) painter.rotate(rotation);
                        painter.scale(sc, sc);
                        painter.translate(-width * 0.5, -height * 0.5);
                        painter.drawImage(0, 0, input);
                        painter.restore();
                    } else {
                        painter.setOpacity(opacity);
                        painter.drawImage(0, 0, input);
                        painter.setOpacity(1.0);
                    }
                }
            } else if (node.type == "svg") {
                const QString fit = paramString(params, "fit", "contain");
                const QString path = node.data.is_object()
                                         ? QString::fromStdString(
                                               node.data.value("svg_path", std::string()))
                                         : QString();
                const QString document = node.data.is_object()
                                             ? QString::fromStdString(
                                                   node.data.value("svg_document", std::string()))
                                             : QString();
                const QImage picture = path.isEmpty()
                                           ? renderSvgDocument(document, width, height, fit, time)
                                           : [&] {
                                                 const QImage fromFile = renderSvgFile(
                                                     path, width, height, fit, time);
                                                 return fromFile.isNull()
                                                            ? renderSvgDocument(
                                                                  document, width, height, fit,
                                                                  time)
                                                            : fromFile;
                                             }();
                if (!picture.isNull()) {
                    const float opacity = clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f);
                    painter.setOpacity(opacity);
                    painter.drawImage(output.rect(), picture);
                    painter.setOpacity(1.0);
                }
            } else if (node.type == "checker") {
                const double cells = clamp(evalParam("cells", 8.0f), 2.0f, 64.0f);
                const double cell = std::max(4.0, std::min(width, height) / cells);
                const double scroll =
                    evalParam("offset", 0.0f) * cell +
                    std::fmod(time * evalParam("speed", 0.0f) * cell, cell * 2.0);
                const QColor a = paramColor(params, "color_a", "#0E1012");
                const QColor b = paramColor(params, "color_b", "#80FFD2");
                const int cols = static_cast<int>(std::ceil(width / cell)) + 2;
                const int rows = static_cast<int>(std::ceil(height / cell)) + 2;
                const int startCol = static_cast<int>(std::floor(-scroll / cell)) - 1;
                const int startRow = -1;
                for (int row = 0; row < rows; ++row) {
                    for (int col = 0; col < cols; ++col) {
                        const int cx = startCol + col;
                        const QColor& color = ((cx + startRow + row) & 1) ? b : a;
                        painter.fillRect(QRectF(cx * cell + scroll, (startRow + row) * cell,
                                                cell + 1.0, cell + 1.0),
                                         color);
                    }
                }
            } else if (node.type == "pop_pattern") {
                PopPatternStyle ps;
                ps.mode = paramString(params, "mode", "comic_sunburst");
                ps.colorA = paramColor(params, "color_a", "#FFE600");
                ps.colorB = paramColor(params, "color_b", "#FF2E93");
                ps.colorC = paramColor(params, "color_c", "#2B6BFF");
                ps.ink = paramColor(params, "ink_color", "#0A0A0C");
                ps.background = paramColor(params, "background", "#0A0A0C");
                ps.density = clamp(evalParam("density", 18.0f), 2.0f, 48.0f);
                ps.speed = clamp(evalParam("speed", 0.25f), 0.0f, 4.0f);
                ps.angle = evalParam("angle", 0.0f);
                ps.warp = clamp(evalParam("warp", 0.35f), 0.0f, 1.0f);
                ps.seed = evalParam("seed", 7.0f);
                ps.backdrop = clamp(evalParam("backdrop_opacity", 1.0f), 0.0f, 1.0f);
                paintPopPattern(painter, width, height, time, ps);
            } else if (node.type == "pattern") {
                paintVectorPattern(painter, output.rect(), index, params, spec, 0.0, 0.0, 1.0, 1.0,
                                   0.0);
            } else if (node.type == "strobe") {
                const double division =
                    std::max(1.0, static_cast<double>(evalParam("division", 1.0f)));
                double phase = std::fmod(beat / division, 1.0);
                if (phase < 0.0) phase += 1.0;
                const double duty = clamp(evalParam("duty", 0.25f), 0.01f, 0.99f);
                const double softness = clamp(evalParam("fade", 0.15f), 0.0f, 0.49f);
                double level = phase < duty ? 1.0 : 0.0;
                if (softness > 0.001) {
                    const double rise = std::min(1.0, phase / softness);
                    const double fall = std::min(1.0, std::max(0.0, duty - phase) / softness);
                    level = phase < duty ? std::min(rise, fall) : 0.0;
                }
                if (paramBool(params, "invert", false)) level = 1.0 - level;
                const double backgroundOpacity =
                    clamp(evalParam("background_opacity", 1.0f), 0.0, 1.0);
                if (backgroundOpacity > 0.001) {
                    QColor background = paramColor(params, "background", "#000000");
                    background.setAlphaF(background.alphaF() * backgroundOpacity);
                    painter.fillRect(output.rect(), background);
                }
                QColor flash = paramColor(params, "color", "#FFFFFF");
                flash.setAlphaF(flash.alphaF() * level);
                painter.fillRect(output.rect(), flash);
            } else if (node.type == "audio_ribbon") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "ribbon_3d");
                const int layers =
                    std::clamp(static_cast<int>(std::lround(evalParam("layers", 5.0f))), 1, 12);
                const double amp = clamp(evalParam("amp", 1.0f), 0.1f, 3.0f);
                const double lineW = clamp(evalParam("thickness", 2.2f), 0.5f, 8.0f);
                const double speed = evalParam("speed", 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#B18CFF");

                float audioDrive = 1.0f;
                bool hasAudioPort = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("audio");
                    if (cit != nodeIt->second.end() && cit->second < numNodes) {
                        hasAudioPort = true;
                        if (pool.hasFloatOutput[cit->second]) {
                            audioDrive = 0.45f + pool.floatOutputs[cit->second] * 1.45f;
                        }
                    }
                }
                const bool useLiveWave = useLiveAudio && hasAudioPort;
                if (useLiveWave) {
                    const float rms = telemetry->masterRms.load(std::memory_order_relaxed);
                    audioDrive = std::max(audioDrive, 0.55f + rms * 2.2f);
                }

                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;
                const double sx = static_cast<double>(clipXform.scaleX);
                const double sy = static_cast<double>(clipXform.scaleY);

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(sx, sy);

                for (int l = 0; l < layers; ++l) {
                    const double lt =
                        (layers > 1) ? static_cast<double>(l) / (layers - 1) : 0.0;
                    QColor c(
                        static_cast<int>(colA.red() + (colB.red() - colA.red()) * lt),
                        static_cast<int>(colA.green() + (colB.green() - colA.green()) * lt),
                        static_cast<int>(colA.blue() + (colB.blue() - colA.blue()) * lt),
                        static_cast<int>(235 * (1.0 - lt * 0.45)));
                    QPen pen(c, lineW);
                    pen.setCapStyle(Qt::RoundCap);
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);

                    QPainterPath path;
                    if (mode == QStringLiteral("lissajous_xy")) {
                        const double radius = std::min(width, height) * 0.36 * amp * audioDrive;
                        const int steps = 160;
                        const double freqX = 3.0 + l * 0.5;
                        const double freqY = 2.0 + l * 0.25;
                        const double ph = time * speed * 2.2 + l * 0.42;
                        for (int s = 0; s <= steps; ++s) {
                            const double u = static_cast<double>(s) / steps * 6.2831853;
                            double wl = 0.0, wr = 0.0;
                            if (useLiveWave) {
                                const size_t wi =
                                    static_cast<size_t>((s + l * 5)) &
                                    (LiveAudioTelemetry::kWaveSamples - 1);
                                wl = telemetry->waveLeft[wi].load(std::memory_order_relaxed) * 0.28;
                                wr = telemetry->waveRight[wi].load(std::memory_order_relaxed) * 0.28;
                            }
                            const double px = (std::sin(u * freqX + ph) + wl) * radius;
                            const double py = (std::cos(u * freqY + ph * 0.7) + wr) * radius;
                            if (s == 0) path.moveTo(px, py);
                            else path.lineTo(px, py);
                        }
                    } else {
                        const int steps = 96;
                        const double spanW = width * 0.88;
                        const double yBase = (lt - 0.5) * height * 0.36;
                        const double waveH = height * 0.16 * amp * audioDrive;
                        const double ph = time * speed * 3.5 + l * 0.65;
                        for (int s = 0; s <= steps; ++s) {
                            const double u = static_cast<double>(s) / steps;
                            const double env = std::sin(u * 3.14159265);
                            const double px = (u - 0.5) * spanW;
                            double sig = std::sin(u * 12.0 + ph) * 0.65 +
                                         std::cos(u * 23.0 - ph * 1.3) * 0.35;
                            if (useLiveWave) {
                                const double wfPos =
                                    u * (LiveAudioTelemetry::kWaveSamples - 1);
                                const size_t idx0 = static_cast<size_t>(wfPos);
                                const size_t idx1 =
                                    std::min(idx0 + 1, LiveAudioTelemetry::kWaveSamples - 1);
                                const double frac = wfPos - static_cast<double>(idx0);
                                const float s0 = (l & 1)
                                    ? telemetry->waveRight[idx0].load(std::memory_order_relaxed)
                                    : telemetry->waveLeft[idx0].load(std::memory_order_relaxed);
                                const float s1 = (l & 1)
                                    ? telemetry->waveRight[idx1].load(std::memory_order_relaxed)
                                    : telemetry->waveLeft[idx1].load(std::memory_order_relaxed);
                                const double liveS = s0 + (s1 - s0) * frac;
                                sig = sig * 0.42 + liveS * 0.95;
                            }
                            const double py = yBase + sig * waveH * env;
                            if (s == 0) path.moveTo(px, py);
                            else path.lineTo(px, py);
                        }
                    }
                    painter.drawPath(path);
                }
                painter.restore();
            } else if (node.type == "reaction_diffusion") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#101318");
                if (backdrop > 0.001) {
                    QColor bg = colB;
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const double scale = clamp(evalParam("scale", 2.2f), 0.5f, 6.0f);
                const double feed = clamp(evalParam("feed", 0.055f), 0.01f, 0.10f);
                const double kill = clamp(evalParam("kill", 0.062f), 0.03f, 0.08f);
                const double speed = evalParam("speed", 1.0f);
                const double sharp = clamp(evalParam("sharpness", 0.65f), 0.1f, 1.0f);
                const QString preset = paramString(params, "preset", "coral_maze");
                const int presetKind = (preset == QStringLiteral("mitosis_cells"))      ? 1
                                       : (preset == QStringLiteral("pulsing_solitons")) ? 2
                                                                                        : 0;

                // Procedural Gray-Scott Turing instability field rendered onto a pooled sub-grid
                // with separable 1D trig precomputation (~100x fewer sin/cos evaluations).
                const int gridW = std::clamp(width / 6, 48, 220);
                const int gridH = std::clamp(height / 6, 28, 130);
                QImage& rdImg = pool.subGrids[index];
                if (rdImg.isNull() || rdImg.width() != gridW || rdImg.height() != gridH) {
                    rdImg = QImage(gridW, gridH, QImage::Format_ARGB32_Premultiplied);
                }
                const double tPhase = time * speed * 1.4 + beat * 0.35;
                const double freqBase = (4.5 + feed * 40.0) * scale;
                const double warpAmt = 1.2 + (kill - 0.03) * 35.0;
                const double sx = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleX)));
                const double sy = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleY)));
                const double sharpGain = 0.4 + sharp * 1.4;
                const int colAR = colA.red(), colAG = colA.green(), colAB = colA.blue();

                std::array<double, 224> nxTab{};
                std::array<double, 224> warpYTab{};
                for (int x = 0; x < gridW; ++x) {
                    const double nx =
                        ((static_cast<double>(x) / gridW - 0.5) - clipXform.posXNorm) / sx;
                    nxTab[static_cast<size_t>(x)] = nx;
                    warpYTab[static_cast<size_t>(x)] =
                        std::cos(nx * freqBase * 0.8 - tPhase * 0.9) * warpAmt;
                }

                for (int y = 0; y < gridH; ++y) {
                    QRgb* scan = reinterpret_cast<QRgb*>(rdImg.scanLine(y));
                    const double ny =
                        ((static_cast<double>(y) / gridH - 0.5) - clipXform.posYNorm) / sy;
                    const double ny2 = ny * ny;
                    const double warpX = std::sin(ny * freqBase * 0.8 + tPhase) * warpAmt;
                    const double nyFreq = ny * freqBase;
                    for (int x = 0; x < gridW; ++x) {
                        const double nx = nxTab[static_cast<size_t>(x)];
                        const double r2 = nx * nx + ny2;
                        if (r2 >= 0.2304) { // 0.48^2
                            scan[x] = 0;
                            continue;
                        }
                        const double r = std::sqrt(r2);
                        const double safeFade = std::clamp((0.48 - r) * (1.0 / 0.12), 0.0, 1.0);
                        const double wx = nx * freqBase + warpX;
                        const double wy = nyFreq + warpYTab[static_cast<size_t>(x)];
                        double field = 0.0;
                        if (presetKind == 1) {
                            field = std::cos(r * freqBase * 2.4 - tPhase * 2.0) *
                                    std::sin(wx * 1.2) * std::cos(wy * 1.2);
                        } else if (presetKind == 2) {
                            field = std::sin(r * freqBase * 3.0 - tPhase * 2.5) +
                                    0.5 * std::cos(wx + wy);
                        } else {
                            field = std::sin(wx) * std::cos(wy) +
                                    0.55 * std::sin(wx * 1.7 - wy * 1.3 + tPhase);
                        }
                        const double cell =
                            std::clamp(0.5 + field * sharpGain, 0.0, 1.0) * safeFade;
                        const int a = static_cast<int>(cell * 255.0);
                        scan[x] = qRgba((colAR * a) / 255, (colAG * a) / 255, (colAB * a) / 255, a);
                    }
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(output.rect(), rdImg);
            } else if (node.type == "voronoi") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "plexus_voronoi");
                const bool drawDual = (mode == QStringLiteral("plexus_voronoi") ||
                                       mode == QStringLiteral("voronoi_cells"));
                const int numPts =
                    std::clamp(static_cast<int>(std::lround(evalParam("points", 24.0f))), 6, 64);
                const double reach = clamp(evalParam("reach", 0.28f), 0.08f, 0.65f);
                const double pulse = clamp(evalParam("pulse", 0.25f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.65f);
                const double lineW = clamp(evalParam("line_width", 1.6f), 0.5f, 6.0f);
                const QColor col = paramColor(params, "color", "#80FFD2");
                const QColor accCol = paramColor(params, "accent", "#FF9F0A");

                const double minDim = std::min(width, height);
                const double safeR = minDim * 0.42 * (1.0 + pulse * 0.25);
                const double maxDist = minDim * reach;
                const double maxDist2 = maxDist * maxDist;
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                pool.pointScratch.resize(static_cast<size_t>(numPts));
                for (int i = 0; i < numPts; ++i) {
                    const double seedA = i * 2.3999632 + 0.5; // Golden angle distribution
                    const double normR = std::sqrt(static_cast<double>(i + 0.5) / numPts);
                    const double orbitA =
                        seedA + time * speed * (0.35 + 0.25 * std::sin(i * 1.7));
                    const double r =
                        safeR * normR * (0.85 + 0.15 * std::sin(time * speed * 1.8 + i));
                    pool.pointScratch[static_cast<size_t>(i)] =
                        QPointF(std::cos(orbitA) * r, std::sin(orbitA) * r);
                }

                // Draw Plexus proximity lines & Voronoi/Delaunay edges (squared-distance reject first)
                for (int i = 0; i < numPts; ++i) {
                    const QPointF pi = pool.pointScratch[static_cast<size_t>(i)];
                    for (int j = i + 1; j < numPts; ++j) {
                        const QPointF pj = pool.pointScratch[static_cast<size_t>(j)];
                        const double dx = pi.x() - pj.x();
                        const double dy = pi.y() - pj.y();
                        const double d2 = dx * dx + dy * dy;
                        if (d2 < maxDist2) {
                            const double d = std::sqrt(d2);
                            const double alpha = std::clamp(1.0 - d / maxDist, 0.0, 1.0);
                            QColor edgeCol = col;
                            edgeCol.setAlphaF(alpha * 0.85);
                            painter.setPen(QPen(edgeCol, lineW));
                            painter.drawLine(pi, pj);

                            if (drawDual) {
                                const QPointF mid = (pi + pj) * 0.5;
                                const QPointF perp(-dy * 0.28, dx * 0.28);
                                QColor vCol = accCol;
                                vCol.setAlphaF(alpha * 0.55);
                                painter.setPen(QPen(vCol, lineW * 0.8));
                                painter.drawLine(mid - perp, mid + perp);
                            }
                        }
                    }
                }

                // Draw cellular seed nodes
                painter.setPen(Qt::NoPen);
                for (int i = 0; i < numPts; ++i) {
                    painter.setBrush((i % 3 == 0) ? accCol : col);
                    const double nr = (i % 3 == 0) ? (lineW * 1.9) : (lineW * 1.3);
                    painter.drawEllipse(pool.pointScratch[static_cast<size_t>(i)], nr, nr);
                }
                painter.restore();
            } else if (node.type == "fx_glitch") {
                const QImage& src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "rgb_glitch");
                    const float amount = clamp(evalParam("amount", 0.45f), 0.0f, 1.0f);
                    const int freq = std::clamp(
                        static_cast<int>(std::lround(evalParam("frequency", 16.0f))), 2, 64);
                    const float speed = evalParam("speed", 1.0f);
                    const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);

                    if (amount <= 0.005f || mix <= 0.005f) {
                        painter.drawImage(0, 0, src);
                    } else if (mode == QStringLiteral("halftone")) {
                        painter.setPen(Qt::NoPen);
                        const int step = std::max(4, std::min(width, height) / freq);
                        for (int y = step / 2; y < height; y += step) {
                            const QRgb* scan = reinterpret_cast<const QRgb*>(
                                src.constScanLine(std::min(y, src.height() - 1)));
                            for (int x = step / 2; x < width; x += step) {
                                const QRgb px = scan[std::min(x, src.width() - 1)];
                                const int a = qAlpha(px);
                                if (a < 8) continue;
                                const double luma =
                                    (0.299 * qRed(px) + 0.587 * qGreen(px) + 0.114 * qBlue(px)) /
                                    255.0;
                                const double rad = (step * 0.55) * luma * (0.4 + amount * 0.8);
                                if (rad > 0.5) {
                                    painter.setBrush(QColor::fromRgba(px));
                                    painter.drawEllipse(QPointF(x, y), rad, rad);
                                }
                            }
                        }
                    } else {
                        // Slice displacement + RGB chromatic split glitch
                        const int slices = std::clamp(freq, 4, 48);
                        const int sliceH = std::max(2, height / slices);
                        const int phaseSeed = static_cast<int>(std::floor(time * speed * 14.0));
                        for (int s = 0; s < slices; ++s) {
                            const int y0 = s * sliceH;
                            const int h = std::min(sliceH, height - y0);
                            if (h <= 0) break;
                            const uint32_t hVal =
                                static_cast<uint32_t>((s * 193 + phaseSeed * 97) * 2654435761u);
                            const float rNorm =
                                static_cast<float>(hVal & 0xFFFFu) / 32768.0f - 1.0f;
                            const int shiftX =
                                (std::fabs(rNorm) > (1.0f - amount * 0.75f))
                                    ? static_cast<int>(rNorm * width * 0.12f * amount)
                                    : 0;
                            const QRect sliceRect(0, y0, width, h);
                            painter.drawImage(QPoint(shiftX, y0), src, sliceRect);
                        }
                        if (mode == QStringLiteral("rgb_glitch") ||
                            mode == QStringLiteral("bloom")) {
                            const int rgbOffset =
                                std::max(2, static_cast<int>(width * 0.022f * amount));
                            painter.setCompositionMode(QPainter::CompositionMode_Plus);
                            painter.setOpacity(0.45 * amount * mix);
                            painter.drawImage(QPoint(-rgbOffset, 0), src);
                            painter.drawImage(QPoint(rgbOffset, 0), src);
                            painter.setOpacity(1.0);
                            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                        }
                    }
                }
            } else if (node.type == "trails") {
                const QImage& src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "infinite_tunnel");
                    const double decay = clamp(evalParam("decay", 0.78f), 0.1f, 0.96f);
                    const int echoes = std::clamp(
                        static_cast<int>(std::lround(evalParam("echoes", 6.0f))), 2, 12);
                    const double zoomStep = clamp(evalParam("zoom", 92.0f), 70.0f, 130.0f) / 100.0;
                    const double rotStep = evalParam("rotation", 8.0f);
                    const double shiftX = evalParam("shift_x", 0.0f) * width / 100.0;
                    const double shiftY = evalParam("shift_y", 0.0f) * height / 100.0;

                    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                    if (mode == QStringLiteral("rgb_echo") ||
                        mode == QStringLiteral("infinite_tunnel")) {
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    }
                    // Paint deepest echo first, newest input frame last on top
                    for (int e = echoes; e >= 0; --e) {
                        const double op = std::pow(decay, static_cast<double>(e));
                        if (op < 0.015) continue;
                        const double sc = std::pow(zoomStep, static_cast<double>(e));
                        const double rot =
                            rotStep * e +
                            ((mode == QStringLiteral("spiral_vortex")) ? time * 18.0 * (e * 0.2) : 0.0);
                        painter.save();
                        painter.setOpacity(op);
                        painter.translate(width * 0.5 + shiftX * e, height * 0.5 + shiftY * e);
                        if (std::fabs(rot) > 1e-4) painter.rotate(rot);
                        painter.scale(sc, sc);
                        painter.drawImage(-width * 0.5, -height * 0.5, src);
                        painter.restore();
                    }
                    painter.setOpacity(1.0);
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                }
            } else if (node.type == "kaleidoscope") {
                const QImage& src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "radial_kaleido");
                    const int segs = std::clamp(
                        static_cast<int>(std::lround(evalParam("segments", 6.0f))), 2, 24);
                    const double baseAngle =
                        evalParam("angle", 0.0f) + time * evalParam("speed", 0.4f) * 45.0;
                    const double zoom = clamp(evalParam("zoom", 110.0f), 50.0f, 250.0f) / 100.0;

                    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                    if (mode == QStringLiteral("quad_mirror")) {
                        // Zero-allocation 4-quadrant mirror via QPainter affine transforms
                        static constexpr double kQuadrants[4][4] = {
                            {0.0, 0.0, 0.5, 0.5},
                            {1.0, 0.0, -0.5, 0.5},
                            {0.0, 1.0, 0.5, -0.5},
                            {1.0, 1.0, -0.5, -0.5},
                        };
                        for (const auto& q : kQuadrants) {
                            painter.save();
                            painter.translate(q[0] * width, q[1] * height);
                            painter.scale(q[2], q[3]);
                            painter.drawImage(0, 0, src);
                            painter.restore();
                        }
                    } else {
                        const double sliceDeg = 360.0 / segs;
                        const double rad = std::hypot(width, height) * 0.6;
                        const double halfA = (sliceDeg * 0.52) * 3.14159265 / 180.0;
                        QPainterPath wedge;
                        wedge.moveTo(0.0, 0.0);
                        wedge.lineTo(std::cos(-halfA) * rad, std::sin(-halfA) * rad);
                        wedge.lineTo(std::cos(halfA) * rad, std::sin(halfA) * rad);
                        wedge.closeSubpath();

                        for (int s = 0; s < segs; ++s) {
                            painter.save();
                            painter.translate(width * 0.5, height * 0.5);
                            painter.rotate(s * sliceDeg);
                            painter.setClipPath(wedge);

                            if (s & 1) painter.scale(1.0, -1.0);
                            painter.rotate(baseAngle);
                            painter.scale(zoom, zoom);
                            painter.drawImage(-width * 0.5, -height * 0.5, src);
                            painter.restore();
                        }
                    }
                }
            } else if (node.type == "cloner") {
                const QImage& src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "radial_ring");
                    const int clones = std::clamp(
                        static_cast<int>(std::lround(evalParam("clones", 6.0f))), 1, 16);
                    const int rows = std::clamp(
                        static_cast<int>(std::lround(evalParam("rows", 3.0f))), 1, 12);
                    const double scale =
                        std::clamp(static_cast<double>(evalParam("scale", 70.0f)) / 100.0, 0.15, 2.0);
                    const double spread =
                        std::clamp(static_cast<double>(evalParam("spread", 60.0f)) / 100.0, 0.0, 1.0);
                    const double angleDeg = static_cast<double>(evalParam("angle", 0.0f));
                    const double speed = static_cast<double>(evalParam("speed", 0.35f));
                    const bool orient = paramBool(params, "orient", true);

                    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                    if (mode == QStringLiteral("brick_grid") ||
                        mode == QStringLiteral("mirror_tiles")) {
                        const bool mirrorTiles = (mode == QStringLiteral("mirror_tiles"));
                        const double cellW = static_cast<double>(width) / clones;
                        const double cellH = static_cast<double>(height) / rows;
                        const double scroll = std::fmod(time * speed * 0.4, 1.0);
                        for (int ry = 0; ry < rows; ++ry) {
                            const double stagger = ((ry & 1) ? spread * 0.5 : 0.0) + scroll;
                            for (int cx = -1; cx <= clones; ++cx) {
                                const double px = (cx + std::fmod(stagger, 1.0)) * cellW + cellW * 0.5;
                                const double py = ry * cellH + cellH * 0.5;
                                painter.save();
                                painter.translate(px, py);
                                painter.rotate(angleDeg);
                                const double sx =
                                    (cellW / std::max(1, src.width())) * scale *
                                    ((mirrorTiles && (std::abs(cx) & 1)) ? -1.0 : 1.0);
                                const double sy =
                                    (cellH / std::max(1, src.height())) * scale *
                                    ((mirrorTiles && (ry & 1)) ? -1.0 : 1.0);
                                painter.scale(sx, sy);
                                painter.drawImage(QPointF(-src.width() * 0.5, -src.height() * 0.5),
                                                  src);
                                painter.restore();
                            }
                        }
                    } else if (mode == QStringLiteral("linear_stack")) {
                        const double rad = (angleDeg + time * speed * 45.0) * 3.14159265 / 180.0;
                        const double dx = std::cos(rad) * width * spread * 0.72;
                        const double dy = std::sin(rad) * height * spread * 0.72;
                        for (int i = 0; i < clones; ++i) {
                            const double rel =
                                (clones > 1) ? (static_cast<double>(i) / (clones - 1) - 0.5) : 0.0;
                            const double s = scale * std::max(0.2, 1.0 - i * 0.04);
                            painter.save();
                            painter.translate(width * 0.5 + dx * rel, height * 0.5 + dy * rel);
                            if (orient) painter.rotate(angleDeg * rel);
                            painter.scale(s, s);
                            painter.drawImage(QPointF(-src.width() * 0.5, -src.height() * 0.5), src);
                            painter.restore();
                        }
                    } else {
                        // radial_ring
                        const double radius = std::min(width, height) * 0.36 * spread;
                        const double baseRad = (angleDeg + time * speed * 60.0) * 3.14159265 / 180.0;
                        const double s = scale * 0.48;
                        for (int i = 0; i < clones; ++i) {
                            const double theta = baseRad + 6.283185307 * i / clones;
                            painter.save();
                            painter.translate(width * 0.5 + std::cos(theta) * radius,
                                              height * 0.5 + std::sin(theta) * radius);
                            if (orient) painter.rotate(theta * 180.0 / 3.14159265 + 90.0);
                            painter.scale(s, s);
                            painter.drawImage(QPointF(-src.width() * 0.5, -src.height() * 0.5), src);
                            painter.restore();
                        }
                    }
                }
            } else if (node.type == "audio_analyzer") {
                const QString style = paramString(params, "style", "bars");
                const int requestedBands =
                    std::clamp(static_cast<int>(std::lround(evalParam("bands", 48.0f))), 4, 96);
                const int bandCount = style == QStringLiteral("octave") ? 10 : requestedBands;
                float minFreq = std::clamp(evalParam("min_freq", 20.0f), 20.0f, 22000.0f);
                float maxFreq = std::clamp(evalParam("max_freq", 20000.0f), 20.0f, 22000.0f);
                if (maxFreq < minFreq + 20.0f) maxFreq = std::min(22000.0f, minFreq + 20.0f);
                float minDb = std::clamp(evalParam("min_db", -85.0f), -110.0f, -20.0f);
                float maxDb = std::clamp(evalParam("max_db", -25.0f), minDb + 5.0f, 0.0f);
                if (maxDb <= minDb) maxDb = std::min(0.0f, minDb + 5.0f);
                const float sensitivity = std::clamp(evalParam("sensitivity", 1.0f), 0.25f, 4.0f);
                const float smoothing = std::clamp(evalParam("smoothing", 0.72f), 0.0f, 0.95f);
                const QString outputBand = paramString(params, "output_band", "low");
                const bool showPeaks = paramBool(params, "peaks", true);
                const bool ledBars = paramBool(params, "led", false);
                const QString mirror = paramString(params, "mirror", "none");
                const QString gradientName = paramString(params, "gradient", "prism");
                const float bgOpacity =
                    clamp(evalParam("background_opacity", 1.0f), 0.0f, 1.0f);
                const float barGap = clamp(evalParam("bar_gap", 0.12f), 0.0f, 0.6f);
                const float lineWidth = clamp(evalParam("line_width", 2.0f), 0.5f, 8.0f);
                const QColor customA = paramColor(params, "color_a", "#FF2E93");
                const QColor customB = paramColor(params, "color_b", "#80FFD2");

                std::array<float, media::SpectrumTap::kBandCount> rawDb{};
                uint64_t spectrumSerial = 0;
                const bool liveSpectrum =
                    media::SpectrumTap::instance().latest(rawDb, &spectrumSerial);
                if (!liveSpectrum) {
                    // Node Editor preview / stopped engine: lightweight synthetic movement so
                    // the card/preview is still recognizable without needing any audio device.
                    for (int k = 0; k < media::SpectrumTap::kBandCount; ++k) {
                        const float u = static_cast<float>(k) /
                                        static_cast<float>(media::SpectrumTap::kBandCount - 1);
                        const float hump = std::exp(-(u - 0.35f) * (u - 0.35f) * 18.0f);
                        const float slide = 0.5f + 0.5f * std::sin(
                            static_cast<float>(time) * 3.2f + u * 17.0f);
                        const float floor = 0.28f + 0.25f * slide;
                        rawDb[static_cast<size_t>(k)] =
                            -78.0f + 46.0f * std::clamp(floor * (0.55f + 0.65f * hump), 0.0f, 1.0f);
                    }
                }

                SpectrumNodeState& st = pool.spectrumStates[index];
                if (st.nodeId != node.id || st.bandCount != bandCount) {
                    st = SpectrumNodeState{};
                    st.nodeId = node.id;
                    st.bandCount = bandCount;
                }
                double dt = 1.0 / 30.0;
                if (st.lastTime >= 0.0 && time > st.lastTime)
                    dt = std::min(0.25, time - st.lastTime);
                st.lastTime = time;
                float alpha = smoothing <= 0.001f
                                  ? 1.0f
                                  : 1.0f - std::pow(smoothing, static_cast<float>(dt * 60.0));
                alpha = std::clamp(alpha, 0.02f, 1.0f);
                const float freqRatio = maxFreq / minFreq;
                const float dbSpan = std::max(1.0f, maxDb - minDb);
                for (int j = 0; j < bandCount; ++j) {
                    const float t0 = static_cast<float>(j) / static_cast<float>(bandCount);
                    const float t1 = static_cast<float>(j + 1) / static_cast<float>(bandCount);
                    const float f0 = minFreq * std::pow(freqRatio, t0);
                    const float f1 = minFreq * std::pow(freqRatio, t1);
                    const float db = averageSpectrumBandDb(rawDb, f0, f1);
                    float level = std::clamp((db - minDb) / dbSpan * sensitivity, 0.0f, 1.0f);
                    const float prev = st.levels[static_cast<size_t>(j)];
                    const float attack = level > prev ? std::min(1.0f, alpha * 1.35f + 0.06f)
                                                      : alpha;
                    const float smoothed = prev + (level - prev) * attack;
                    st.levels[static_cast<size_t>(j)] = smoothed;
                    float& peak = st.peaks[static_cast<size_t>(j)];
                    if (smoothed >= peak)
                        peak = smoothed;
                    else
                        peak = std::max(smoothed, peak - 0.55f * static_cast<float>(dt));
                }

                // Float modulation output selectable by band, using the same dB scale,
                // sensitivity, smoothing and live snapshot as the visual bars.
                float outLo = 20.0f;
                float outHi = 250.0f;
                if (outputBand == QStringLiteral("low_mid")) {
                    outLo = 250.0f;
                    outHi = 1000.0f;
                } else if (outputBand == QStringLiteral("mid")) {
                    outLo = 1000.0f;
                    outHi = 4000.0f;
                } else if (outputBand == QStringLiteral("high")) {
                    outLo = 4000.0f;
                    outHi = 20000.0f;
                } else if (outputBand == QStringLiteral("level")) {
                    outLo = 20.0f;
                    outHi = 20000.0f;
                }
                outLo = std::max(outLo, minFreq);
                outHi = std::min(outHi, maxFreq);
                if (outHi <= outLo) outHi = std::min(maxFreq, outLo + 20.0f);
                const float outDb = averageSpectrumBandDb(rawDb, outLo, outHi);
                const float outTarget =
                    std::clamp((outDb - minDb) / dbSpan * sensitivity, 0.0f, 1.0f);
                st.outputValue += (outTarget - st.outputValue) * alpha;
                st.outputValue = std::clamp(st.outputValue, 0.0f, 1.0f);
                pool.floatOutputs[index] = st.outputValue;
                pool.hasFloatOutput[index] = 1;

                std::array<SpectrumColorStop, 8> stops{};
                const int stopCount = buildSpectrumStops(gradientName, customA, customB, stops);

                painter.save();
                if (bgOpacity > 0.001f) {
                    QColor bg = paramColor(params, "background", "#07090B");
                    bg.setAlphaF(bg.alphaF() * bgOpacity);
                    painter.fillRect(output.rect(), bg);
                }
                const double margin = std::max(2.0, std::min(width, height) * 0.025);
                const QRectF area(margin, margin, std::max(1.0, width - margin * 2.0),
                                  std::max(1.0, height - margin * 2.0));
                const double bottom = area.bottom();
                const double areaH = area.height() * 0.94;
                const double top = bottom - areaH;

                if (style == QStringLiteral("bars") || style == QStringLiteral("octave")) {
                    QLinearGradient grad(0.0, bottom, 0.0, top);
                    for (int i = 0; i < stopCount; ++i)
                        grad.setColorAt(stops[static_cast<size_t>(i)].pos,
                                        stops[static_cast<size_t>(i)].color);
                    const QBrush barBrush(grad);
                    const bool mirrored = mirror != QStringLiteral("none");
                    const double slotW = area.width() / (bandCount * (mirrored ? 2 : 1));
                    const double gapPx = std::clamp(static_cast<double>(barGap), 0.0, 0.6) * slotW;
                    const double barW = std::max(1.0, slotW - gapPx);
                    const double centerX = area.center().x();
                    auto drawBar = [&](int bandIndex, double x) {
                        const float level = st.levels[static_cast<size_t>(bandIndex)];
                        const float peak = st.peaks[static_cast<size_t>(bandIndex)];
                        const double h = static_cast<double>(level) * areaH;
                        if (h >= 1.0) {
                            if (ledBars) {
                                const int segments = std::clamp(
                                    static_cast<int>(areaH / std::max(4.0, barW * 0.9)), 6, 22);
                                const double segH = areaH / segments;
                                const double segGap = std::max(1.0, segH * 0.22);
                                for (int seg = 0; seg < segments; ++seg) {
                                    const double segBottom = bottom - seg * segH;
                                    const double segTop = segBottom - segH;
                                    if (segTop < bottom - h) break;
                                    const QRectF r(x, segTop + segGap * 0.5, barW,
                                                   std::max(1.0, segH - segGap));
                                    painter.fillRect(r, barBrush);
                                }
                            } else {
                                painter.fillRect(QRectF(x, bottom - h, barW, h), barBrush);
                            }
                        }
                        if (showPeaks && peak > 0.01f) {
                            const double py = bottom - static_cast<double>(peak) * areaH;
                            QColor peakColor = spectrumColorAt(stops, stopCount, peak);
                            peakColor = peakColor.lighter(135);
                            const double peakH = std::max(1.5, std::min(3.5, static_cast<double>(lineWidth)));
                            painter.fillRect(QRectF(x, std::clamp(py - peakH * 0.5, top - peakH,
                                                                 bottom - peakH),
                                                    barW, peakH),
                                             peakColor);
                        }
                    };
                    for (int j = 0; j < bandCount; ++j) {
                        if (!mirrored) {
                            drawBar(j, area.left() + j * slotW + gapPx * 0.5);
                        } else if (mirror == QStringLiteral("center")) {
                            drawBar(j, centerX - (j + 1) * slotW + gapPx * 0.5);
                            drawBar(j, centerX + j * slotW + gapPx * 0.5);
                        } else { // "right": high frequencies meet at the center
                            drawBar(j, area.left() + j * slotW + gapPx * 0.5);
                            drawBar(j, area.right() - (j + 1) * slotW + gapPx * 0.5);
                        }
                    }
                } else if (style == QStringLiteral("line")) {
                    QLinearGradient grad(0.0, bottom, 0.0, top);
                    for (int i = 0; i < stopCount; ++i) {
                        QColor c = stops[static_cast<size_t>(i)].color;
                        grad.setColorAt(stops[static_cast<size_t>(i)].pos, c);
                    }
                    QPainterPath linePath;
                    for (int j = 0; j < bandCount; ++j) {
                        const double x = area.left() +
                                         (static_cast<double>(j) + 0.5) * area.width() / bandCount;
                        const double y = bottom -
                                         static_cast<double>(st.levels[static_cast<size_t>(j)]) *
                                             areaH;
                        if (j == 0)
                            linePath.moveTo(x, y);
                        else
                            linePath.lineTo(x, y);
                    }
                    QPainterPath fillPath = linePath;
                    fillPath.lineTo(area.right(), bottom);
                    fillPath.lineTo(area.left(), bottom);
                    fillPath.closeSubpath();
                    QLinearGradient fillGrad(0.0, bottom, 0.0, top);
                    for (int i = 0; i < stopCount; ++i) {
                        QColor c = stops[static_cast<size_t>(i)].color;
                        c.setAlpha(86);
                        fillGrad.setColorAt(stops[static_cast<size_t>(i)].pos, c);
                    }
                    painter.fillPath(fillPath, fillGrad);
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(QBrush(grad), lineWidth, Qt::SolidLine, Qt::RoundCap,
                                        Qt::RoundJoin));
                    painter.drawPath(linePath);
                    if (showPeaks) {
                        for (int j = 0; j < bandCount; ++j) {
                            const float peak = st.peaks[static_cast<size_t>(j)];
                            if (peak <= 0.01f) continue;
                            const double x =
                                area.left() + (static_cast<double>(j) + 0.5) * area.width() /
                                                  bandCount;
                            const double y = bottom - static_cast<double>(peak) * areaH;
                            QColor pc = spectrumColorAt(stops, stopCount, peak).lighter(130);
                            painter.setPen(Qt::NoPen);
                            painter.setBrush(pc);
                            painter.drawEllipse(QPointF(x, y), std::max(1.2, lineWidth * 0.55),
                                                std::max(1.2, lineWidth * 0.55));
                        }
                    }
                } else { // "radial"
                    const QPointF center = area.center();
                    const double minDim = std::min(area.width(), area.height());
                    const double innerR = minDim * 0.14;
                    const double outerR = minDim * 0.46;
                    QRadialGradient radialGrad(center, outerR);
                    for (int i = 0; i < stopCount; ++i)
                        radialGrad.setColorAt(stops[static_cast<size_t>(i)].pos,
                                              stops[static_cast<size_t>(i)].color);
                    const double barW = std::max(1.5, (2.0 * 3.14159265358979 * innerR) /
                                                          std::max(1, bandCount) * 0.62);
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(QBrush(radialGrad), barW, Qt::SolidLine, Qt::RoundCap));
                    for (int j = 0; j < bandCount; ++j) {
                        const double angle =
                            -3.14159265358979 * 0.5 + 2.0 * 3.14159265358979 * j / bandCount;
                        const double dx = std::cos(angle);
                        const double dy = std::sin(angle);
                        const double level = st.levels[static_cast<size_t>(j)];
                        const double r1 = innerR + level * (outerR - innerR);
                        if (r1 > innerR + 0.5)
                            painter.drawLine(QPointF(center.x() + dx * innerR,
                                                     center.y() + dy * innerR),
                                             QPointF(center.x() + dx * r1,
                                                     center.y() + dy * r1));
                    }
                    if (showPeaks) {
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(spectrumColorAt(stops, stopCount, 0.85f).lighter(135));
                        for (int j = 0; j < bandCount; ++j) {
                            const float peak = st.peaks[static_cast<size_t>(j)];
                            if (peak <= 0.01f) continue;
                            const double angle =
                                -3.14159265358979 * 0.5 + 2.0 * 3.14159265358979 * j / bandCount;
                            const double r = innerR + peak * (outerR - innerR);
                            painter.drawEllipse(
                                QPointF(center.x() + std::cos(angle) * r,
                                        center.y() + std::sin(angle) * r),
                                std::max(1.2, barW * 0.42), std::max(1.2, barW * 0.42));
                        }
                    }
                }
                painter.restore();
            } else if (node.type == "audio_displace") {
                const QImage& src = inputImage("in");
                const QString mode = paramString(params, "mode", "scanline_displace");
                const float amount = clamp(evalParam("amount", 0.55f), 0.0f, 1.5f);
                const int bands =
                    std::clamp(static_cast<int>(std::lround(evalParam("bands", 28.0f))), 8, 64);
                const float speed = evalParam("speed", 1.0f);
                const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#FF2E93");

                float audioDrive = 0.65f;
                bool hasAudioPort = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("audio");
                    if (cit != nodeIt->second.end() && cit->second < numNodes) {
                        hasAudioPort = true;
                        if (pool.hasFloatOutput[cit->second])
                            audioDrive = 0.35f + pool.floatOutputs[cit->second] * 1.4f;
                    }
                }
                const bool useLiveWave = useLiveAudio && hasAudioPort;
                if (useLiveWave) {
                    const float peak = telemetry->masterPeak.load(std::memory_order_relaxed);
                    audioDrive = std::max(audioDrive, 0.45f + peak * 1.4f);
                }

                if (mode == QStringLiteral("scanline_displace") && !src.isNull()) {
                    const int rowH = std::max(2, height / bands);
                    for (int y = 0; y < height; y += rowH) {
                        const int h = std::min(rowH, height - y);
                        const double u = static_cast<double>(y) / height;
                        double wave = std::sin(u * 18.0 + time * speed * 6.0) * 0.65 +
                                      std::cos(u * 37.0 - beat * 3.14159) * 0.35;
                        if (useLiveWave) {
                            const size_t wi =
                                static_cast<size_t>(u * (LiveAudioTelemetry::kWaveSamples - 1));
                            wave = wave * 0.45 +
                                   telemetry->waveLeft[wi].load(std::memory_order_relaxed) * 1.1;
                        }
                        const int dx =
                            static_cast<int>(wave * width * 0.09 * amount * audioDrive * mix);
                        painter.drawImage(QPoint(dx, y), src, QRect(0, y, width, h));
                    }
                } else if (mode == QStringLiteral("radial_shockwave") && !src.isNull()) {
                    painter.drawImage(0, 0, src);
                    const double pulse = 1.0 + 0.14 * amount * audioDrive *
                                                   std::exp(-std::fmod(beat, 1.0) * 3.5);
                    painter.save();
                    painter.setOpacity(0.55 * mix);
                    painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    painter.translate(width * 0.5, height * 0.5);
                    painter.scale(pulse, pulse);
                    painter.drawImage(-width * 0.5, -height * 0.5, src);
                    painter.restore();
                } else {
                    // Radial EQ Bars or Waterfall Spectrogram
                    if (!src.isNull()) painter.drawImage(0, 0, src);
                    const double cx = width * 0.5 + clipXform.posXNorm * width;
                    const double cy = height * 0.5 + clipXform.posYNorm * height;
                    const double minDim = std::min(width, height);
                    painter.save();
                    painter.translate(cx, cy);
                    painter.scale(clipXform.scaleX, clipXform.scaleY);

                    if (mode == QStringLiteral("radial_eq_bars")) {
                        const double innerR = minDim * 0.16;
                        const double maxBar = minDim * 0.24 * amount * audioDrive;
                        for (int b = 0; b < bands; ++b) {
                            const double t = static_cast<double>(b) / bands;
                            const double ang = t * 6.2831853 + time * speed * 0.4;
                            double spec =
                                std::fabs(std::sin(b * 0.55 + time * speed * 4.5)) *
                                std::exp(-t * 0.8);
                            if (useLiveWave) {
                                const size_t wi =
                                    static_cast<size_t>(b) & (LiveAudioTelemetry::kWaveSamples - 1);
                                const float liveMag = std::fabs(
                                    telemetry->waveLeft[wi].load(std::memory_order_relaxed));
                                spec = spec * 0.45 + liveMag * 0.95;
                            }
                            const double r1 = innerR + spec * maxBar;
                            QColor bc(static_cast<int>(colA.red() + (colB.red() - colA.red()) * t),
                                      static_cast<int>(colA.green() + (colB.green() - colA.green()) * t),
                                      static_cast<int>(colA.blue() + (colB.blue() - colA.blue()) * t),
                                      static_cast<int>(235 * mix));
                            painter.setPen(QPen(bc, std::max(2.0, minDim * 0.012), Qt::SolidLine,
                                                Qt::RoundCap));
                            painter.drawLine(QPointF(std::cos(ang) * innerR, std::sin(ang) * innerR),
                                             QPointF(std::cos(ang) * r1, std::sin(ang) * r1));
                        }
                    } else {
                        // Waterfall 3D horizon spectrum rows
                        const int rows = 10;
                        const double spanW = width * 0.80;
                        for (int r = 0; r < rows; ++r) {
                            const double rt = static_cast<double>(r) / (rows - 1);
                            const double yOff = (rt - 0.5) * height * 0.52;
                            const double persp = 0.55 + rt * 0.45;
                            QPainterPath wf;
                            for (int b = 0; b <= bands; ++b) {
                                const double u = static_cast<double>(b) / bands;
                                const double px = (u - 0.5) * spanW * persp;
                                double waveShape =
                                    std::pow(std::fabs(std::sin(u * 9.0 + time * speed * 3.0 - r * 0.45)),
                                             2.0);
                                if (useLiveWave) {
                                    const size_t wi =
                                        static_cast<size_t>((b + r * 3)) &
                                        (LiveAudioTelemetry::kWaveSamples - 1);
                                    const float liveMag = std::fabs(
                                        telemetry->waveLeft[wi].load(std::memory_order_relaxed));
                                    waveShape = waveShape * 0.45 + liveMag * 0.95;
                                }
                                const double peak =
                                    waveShape * std::sin(u * 3.14159) *
                                    (height * 0.16 * amount * audioDrive);
                                const double py = yOff - peak;
                                if (b == 0) wf.moveTo(px, py);
                                else wf.lineTo(px, py);
                            }
                            QColor lc(static_cast<int>(colB.red() + (colA.red() - colB.red()) * rt),
                                      static_cast<int>(colB.green() + (colA.green() - colB.green()) * rt),
                                      static_cast<int>(colB.blue() + (colA.blue() - colB.blue()) * rt),
                                      static_cast<int>(220 * (0.35 + 0.65 * rt) * mix));
                            painter.setPen(QPen(lc, 2.0));
                            painter.setBrush(Qt::NoBrush);
                            painter.drawPath(wf);
                        }
                    }
                    painter.restore();
                }
            } else if (node.type == "parametric_3d") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString shape = paramString(params, "shape", "torus_knot");
                const double pWind = std::max<double>(1.0, std::round(evalParam("p_wind", 3.0f)));
                const double qWind = std::max<double>(1.0, std::round(evalParam("q_wind", 5.0f)));
                const double morph = clamp(evalParam("morph", 0.45f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.8f);
                const double rx = (evalParam("rot_x", 35.0f) + time * speed * 22.0) * 3.14159265 / 180.0;
                const double ry = (evalParam("rot_y", 25.0f) + time * speed * 36.0) * 3.14159265 / 180.0;
                const double sc = clamp(evalParam("scale", 100.0f), 20.0f, 200.0f) / 100.0;
                const double lw = clamp(evalParam("line_width", 1.8f), 0.5f, 6.0f);
                const QColor col1 = paramColor(params, "color", "#80FFD2");
                const QColor col2 = paramColor(params, "secondary_color", "#B18CFF");

                const double cosX = std::cos(rx), sinX = std::sin(rx);
                const double cosY = std::cos(ry), sinY = std::sin(ry);
                const double unitR = std::min(width, height) * 0.24 * sc;
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                auto project3D = [&](double x, double y, double z, double& depthOut) -> QPointF {
                    const double x1 = x * cosY + z * sinY;
                    const double z1 = -x * sinY + z * cosY;
                    const double y2 = y * cosX - z1 * sinX;
                    const double z2 = y * sinX + z1 * cosX;
                    const double persp = 3.6 / std::max(0.8, 3.6 + z2 * 0.65);
                    depthOut = std::clamp((z2 + 1.8) / 3.6, 0.0, 1.0);
                    return QPointF(x1 * unitR * persp, y2 * unitR * persp);
                };

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                if (shape == QStringLiteral("gerstner_ocean")) {
                    constexpr int gridN = 18;
                    std::array<QPointF, gridN * gridN> proj{};
                    for (int gz = 0; gz < gridN; ++gz) {
                        const double nz = (static_cast<double>(gz) / (gridN - 1) - 0.5) * 2.4;
                        for (int gx = 0; gx < gridN; ++gx) {
                            const double nx = (static_cast<double>(gx) / (gridN - 1) - 0.5) * 2.4;
                            const double ph1 = nx * pWind + time * speed * 2.5;
                            const double ph2 = nz * qWind - time * speed * 1.9;
                            const double dispX = nx - 0.12 * morph * std::sin(ph1);
                            const double dispY =
                                (std::cos(ph1) * 0.55 + std::sin(ph2) * 0.45) * 0.42 * morph;
                            double d = 0.5;
                            proj[static_cast<size_t>(gz * gridN + gx)] = project3D(dispX, -dispY, nz, d);
                        }
                    }
                    for (int gz = 0; gz < gridN; ++gz) {
                        const double t = static_cast<double>(gz) / (gridN - 1);
                        QColor lc(static_cast<int>(col2.red() + (col1.red() - col2.red()) * t),
                                  static_cast<int>(col2.green() + (col1.green() - col2.green()) * t),
                                  static_cast<int>(col2.blue() + (col1.blue() - col2.blue()) * t),
                                  215);
                        painter.setPen(QPen(lc, lw));
                        for (int gx = 0; gx + 1 < gridN; ++gx) {
                            const QPointF& p0 = proj[static_cast<size_t>(gz * gridN + gx)];
                            painter.drawLine(p0, proj[static_cast<size_t>(gz * gridN + gx + 1)]);
                            if (gz + 1 < gridN)
                                painter.drawLine(p0, proj[static_cast<size_t>((gz + 1) * gridN + gx)]);
                        }
                    }
                } else {
                    // Torus Knot (p, q), Mobius Strip, or 3D Supershape ribbon rings
                    const int steps = 180;
                    const bool isMobius = (shape == QStringLiteral("mobius_strip"));
                    const bool isSuper = (shape == QStringLiteral("supershape_3d"));
                    const int strands = isMobius ? 5 : 3;
                    for (int st = 0; st < strands; ++st) {
                        const double vOff = (st - (strands - 1) * 0.5) * 0.22;
                        QPointF prev;
                        for (int i = 0; i <= steps; ++i) {
                            const double u = (static_cast<double>(i) / steps) * 6.2831853;
                            double x = 0.0, y = 0.0, z = 0.0;
                            if (isMobius) {
                                const double halfU = u * 0.5;
                                const double r = 1.25 + vOff * std::cos(halfU) * (0.6 + morph);
                                x = r * std::cos(u);
                                y = r * std::sin(u);
                                z = vOff * std::sin(halfU) * (0.8 + morph);
                            } else if (isSuper) {
                                const double m = std::max(2.0, pWind * 2.0);
                                const double r1 = 0.8 + 0.45 * morph * std::cos(m * u * 0.5);
                                const double phi = vOff * 3.2 + time * speed * 0.5;
                                x = r1 * std::cos(u) * std::cos(phi);
                                y = r1 * std::sin(u) * std::cos(phi);
                                z = r1 * std::sin(phi);
                            } else {
                                // Torus Knot (p, q)
                                const double cq = std::cos(qWind * u);
                                const double sq = std::sin(qWind * u);
                                const double r = 0.95 + (0.32 + 0.25 * morph) * cq;
                                x = r * std::cos(pWind * u) + vOff * 0.35 * cq;
                                y = r * std::sin(pWind * u) + vOff * 0.35 * sq;
                                z = (0.38 + 0.25 * morph) * sq;
                            }
                            double depth = 0.5;
                            const QPointF pt = project3D(x, y, z, depth);
                            if (i > 0) {
                                QColor segCol(
                                    static_cast<int>(col1.red() + (col2.red() - col1.red()) * depth),
                                    static_cast<int>(col1.green() + (col2.green() - col1.green()) * depth),
                                    static_cast<int>(col1.blue() + (col2.blue() - col1.blue()) * depth),
                                    static_cast<int>(240 * (1.0 - depth * 0.35)));
                                painter.setPen(QPen(segCol, lw));
                                painter.drawLine(prev, pt);
                            }
                            prev = pt;
                        }
                    }
                }
                painter.restore();
            } else if (node.type == "lsystem") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "fractal_tree");
                const int depthMax =
                    std::clamp(static_cast<int>(std::lround(evalParam("iterations", 5.0f))), 1, 6);
                const double branchDeg = evalParam("angle", 28.0f);
                const double growth = clamp(evalParam("growth", 0.85f), 0.1f, 1.5f);
                const int sym =
                    std::clamp(static_cast<int>(std::lround(evalParam("symmetry", 4.0f))), 1, 12);
                const double speed = evalParam("speed", 0.65f);
                const double lw = clamp(evalParam("line_width", 1.8f), 0.5f, 6.0f);
                const QColor trunkCol = paramColor(params, "color", "#80FFD2");
                const QColor tipCol = paramColor(params, "tip_color", "#FF9F0A");

                const double minDim = std::min(width, height);
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                if (mode == QStringLiteral("gielis_supershape")) {
                    // Gielis 2D Superformula: r(phi) = (|cos(m*phi/4)|^n2 + |sin(m*phi/4)|^n3)^(-1/n1)
                    const double m = std::max(2.0, static_cast<double>(sym * 2));
                    const double n1 = std::max(0.35, branchDeg / 25.0);
                    const double n2 = 0.7 + 0.6 * std::sin(time * speed * 1.4);
                    const double n3 = 0.7 + 0.6 * std::cos(time * speed * 1.1);
                    const double baseR = minDim * 0.24 * growth;
                    const int rings = std::clamp(depthMax, 1, 5);
                    for (int rIdx = 0; rIdx < rings; ++rIdx) {
                        const double rt = static_cast<double>(rIdx + 1) / rings;
                        QPainterPath sf;
                        const int steps = 200;
                        for (int i = 0; i <= steps; ++i) {
                            const double phi = (static_cast<double>(i) / steps) * 6.2831853 +
                                               time * speed * 0.35 * (rIdx & 1 ? -1.0 : 1.0);
                            const double t1 = std::pow(std::fabs(std::cos(m * phi * 0.25)), n2);
                            const double t2 = std::pow(std::fabs(std::sin(m * phi * 0.25)), n3);
                            const double r =
                                std::min(minDim * 0.44,
                                         baseR * rt * std::pow(std::max(0.08, t1 + t2), -1.0 / n1));
                            const QPointF pt(std::cos(phi) * r, std::sin(phi) * r);
                            if (i == 0) sf.moveTo(pt);
                            else sf.lineTo(pt);
                        }
                        QColor rc(
                            static_cast<int>(trunkCol.red() + (tipCol.red() - trunkCol.red()) * rt),
                            static_cast<int>(trunkCol.green() + (tipCol.green() - trunkCol.green()) * rt),
                            static_cast<int>(trunkCol.blue() + (tipCol.blue() - trunkCol.blue()) * rt),
                            225);
                        painter.setPen(QPen(rc, lw));
                        painter.setBrush(Qt::NoBrush);
                        painter.drawPath(sf);
                    }
                } else {
                    // Recursive L-System branching with radial symmetry
                    const bool isLightning = (mode == QStringLiteral("lightning_arc"));
                    const bool isSnowflake = (mode == QStringLiteral("crystal_snowflake"));
                    const double sway = std::sin(time * speed * 2.0) * 6.0;
                    const double baseLen = minDim * 0.13 * growth;
                    auto drawBranch = [&](auto& self, QPointF p0, double angleDeg, double len,
                                          int depth) -> void {
                        if (depth <= 0 || len < 1.5) return;
                        const double rad = angleDeg * 3.14159265 / 180.0;
                        const QPointF p1(p0.x() + std::cos(rad) * len,
                                         p0.y() + std::sin(rad) * len);
                        const double dt =
                            1.0 - static_cast<double>(depth) / std::max(1, depthMax);
                        QColor bc(
                            static_cast<int>(trunkCol.red() + (tipCol.red() - trunkCol.red()) * dt),
                            static_cast<int>(trunkCol.green() + (tipCol.green() - trunkCol.green()) * dt),
                            static_cast<int>(trunkCol.blue() + (tipCol.blue() - trunkCol.blue()) * dt),
                            230);
                        painter.setPen(QPen(bc, std::max(0.7, lw * (1.0 - dt * 0.55)),
                                            Qt::SolidLine, Qt::RoundCap));
                        painter.drawLine(p0, p1);

                        const double nextLen = len * 0.72;
                        const double jitter =
                            isLightning ? std::sin(depth * 3.7 + time * speed * 12.0) * 18.0 : sway;
                        self(self, p1, angleDeg - branchDeg + jitter, nextLen, depth - 1);
                        self(self, p1, angleDeg + branchDeg + jitter, nextLen, depth - 1);
                        if (isSnowflake && depth > 2) {
                            self(self, p1, angleDeg, nextLen * 0.85, depth - 2);
                        }
                    };

                    const int arms = (mode == QStringLiteral("fractal_tree") && sym <= 1) ? 1 : sym;
                    for (int a = 0; a < arms; ++a) {
                        const double startDeg =
                            (arms == 1) ? -90.0 : (a * 360.0 / arms + time * speed * 12.0);
                        const QPointF root =
                            (arms == 1) ? QPointF(0.0, minDim * 0.34) : QPointF(0.0, 0.0);
                        drawBranch(drawBranch, root, startDeg, baseLen, depthMax);
                    }
                }
                painter.restore();
            } else if (node.type == "metaballs") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#B18CFF");
                const QColor accent = paramColor(params, "accent", "#FFE600");
                const QColor splatCol = paramColor(params, "splat_color", "#FF2E93");
                const QString style = paramString(params, "style", "classic");
                const bool chromeStyle = (style == QStringLiteral("liquid_chrome") ||
                                          style == QStringLiteral("chrome_splatter"));
                const bool splatterStyle = (style == QStringLiteral("ink_splatter") ||
                                            style == QStringLiteral("chrome_splatter"));
                if (backdrop > 0.001) {
                    painter.fillRect(output.rect(), QColor(8, 9, 12, static_cast<int>(backdrop * 255)));
                }
                const int numBlobs =
                    std::clamp(static_cast<int>(std::lround(evalParam("blobs", 7.0f))), 2, 14);
                const double blobR = clamp(evalParam("radius", 0.45f), 0.1f, 1.0f) * 0.14;
                const double thresh = clamp(evalParam("threshold", 0.52f), 0.2f, 0.9f);
                const double spread = clamp(evalParam("spread", 0.55f), 0.1f, 1.0f) * 0.28;
                const double pulse = clamp(evalParam("pulse", 0.30f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.85f);
                const bool outlineOnly = paramBool(params, "outline_only", false);

                struct BlobCenter {
                    double x = 0.0;
                    double y = 0.0;
                    double r2 = 0.01;
                };
                std::array<BlobCenter, 16> blobs{};
                const double rScale = blobR * (1.0 + pulse * 0.30);
                for (int b = 0; b < numBlobs; ++b) {
                    const double a1 = time * speed * (0.7 + b * 0.19) + b * 1.85;
                    const double a2 = time * speed * (0.55 + b * 0.23) + b * 2.4;
                    blobs[static_cast<size_t>(b)].x = std::cos(a1) * spread;
                    blobs[static_cast<size_t>(b)].y = std::sin(a2) * spread;
                    const double rb = rScale * (0.75 + 0.35 * (b % 3) * 0.5);
                    blobs[static_cast<size_t>(b)].r2 = rb * rb;
                }

                const int gridW = std::clamp(width / 5, 56, 240);
                const int gridH = std::clamp(height / 5, 32, 140);
                QImage& mbImg = pool.subGrids[index];
                if (mbImg.isNull() || mbImg.width() != gridW || mbImg.height() != gridH) {
                    mbImg = QImage(gridW, gridH, QImage::Format_ARGB32_Premultiplied);
                }
                const double aspect = static_cast<double>(width) / std::max(1, height);
                const double sx = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleX)));
                const double sy = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleY)));
                const double invThresh = 1.0 / std::max(0.05, 1.5 - thresh);
                const int colBR = colB.red(), colBG = colB.green(), colBB = colB.blue();
                const int dColR = colA.red() - colBR;
                const int dColG = colA.green() - colBG;
                const int dColB = colA.blue() - colBB;
                const int accR = accent.red(), accG = accent.green(), accB = accent.blue();

                std::array<double, 244> pxTab{};
                for (int x = 0; x < gridW; ++x) {
                    pxTab[static_cast<size_t>(x)] =
                        (((static_cast<double>(x) / gridW - 0.5) - clipXform.posXNorm) / sx) *
                        aspect;
                }

                for (int y = 0; y < gridH; ++y) {
                    QRgb* scan = reinterpret_cast<QRgb*>(mbImg.scanLine(y));
                    const double py =
                        ((static_cast<double>(y) / gridH - 0.5) - clipXform.posYNorm) / sy;
                    for (int x = 0; x < gridW; ++x) {
                        const double px = pxTab[static_cast<size_t>(x)];
                        double field = 0.0;
                        for (int b = 0; b < numBlobs; ++b) {
                            const BlobCenter& bc = blobs[static_cast<size_t>(b)];
                            const double dx = px - bc.x;
                            const double dy = py - bc.y;
                            field += bc.r2 / (dx * dx + dy * dy + 0.0008);
                        }
                        if (field < invThresh) {
                            scan[x] = 0;
                            continue;
                        }
                        const double norm = std::clamp((field - invThresh) * 0.65, 0.0, 1.0);
                        int r = 0, g = 0, b = 0;
                        double alpha = std::clamp(norm * 3.5, 0.0, 1.0);
                        if (chromeStyle) {
                            // Hard-banded liquid-metal reflection: black ink edge, bright
                            // silver ridges, acid-yellow chrome bands.
                            alpha = std::clamp(norm * 9.0, 0.0, 1.0);
                            if (outlineOnly) {
                                const double ring = std::fabs(std::sin(norm * 12.0));
                                alpha *= (norm < 0.22 || ring > 0.85) ? 1.0 : 0.06;
                            }
                            const double ridge =
                                std::sin(norm * 17.0 + px * 11.0 - py * 8.0 + time * speed * 2.3);
                            const double bands =
                                0.5 + 0.5 * std::sin(norm * 36.0 + px * 7.0 + py * 6.0 -
                                                    time * speed * 1.7);
                            if (norm < 0.16) {
                                r = 8; g = 8; b = 10;
                            } else if (ridge > 0.62) {
                                r = 255; g = 255; b = 255;
                            } else if (bands > 0.64) {
                                r = colA.red(); g = colA.green(); b = colA.blue();
                            } else if (bands < 0.22) {
                                r = accR; g = accG; b = accB;
                            } else if (bands > 0.44) {
                                r = std::min(255, colA.red() + 55);
                                g = std::min(255, colA.green() + 55);
                                b = std::min(255, colA.blue() + 55);
                            } else {
                                r = colBR; g = colBG; b = colBB;
                            }
                        } else if (splatterStyle) {
                            if (outlineOnly) {
                                const double ring = std::fabs(std::sin(norm * 12.0));
                                alpha *= (norm < 0.22 || ring > 0.85) ? 1.0 : 0.08;
                            }
                            const double t = std::clamp(norm * 1.45, 0.0, 1.0);
                            r = static_cast<int>(colBR + (colA.red() - colBR) * t);
                            g = static_cast<int>(colBG + (colA.green() - colBG) * t);
                            b = static_cast<int>(colBB + (colA.blue() - colBB) * t);
                            // Ink rim around the blob edge.
                            if (norm < 0.20) {
                                r = 8; g = 8; b = 10;
                                alpha = 1.0;
                            }
                        } else {
                            if (outlineOnly) {
                                const double ring = std::fabs(std::sin(norm * 12.0));
                                alpha *= (norm < 0.22 || ring > 0.85) ? 1.0 : 0.08;
                            }
                            r = static_cast<int>(colBR + dColR * norm);
                            g = static_cast<int>(colBG + dColG * norm);
                            b = static_cast<int>(colBB + dColB * norm);
                        }
                        const int a = static_cast<int>(std::clamp(alpha, 0.0, 1.0) * 255.0);
                        scan[x] = qRgba(std::clamp((r * a) / 255, 0, 255),
                                        std::clamp((g * a) / 255, 0, 255),
                                        std::clamp((b * a) / 255, 0, 255), a);
                    }
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(output.rect(), mbImg);

                if (splatterStyle) {
                    // Satellite ink droplets around each liquid blob (deterministic).
                    const QColor dropColor = (style == QStringLiteral("chrome_splatter")) ? splatCol : colA;
                    const double minDim = static_cast<double>(std::min(width, height));
                    const int dropsPerBlob = style == QStringLiteral("chrome_splatter") ? 5 : 7;
                    for (int bi = 0; bi < numBlobs; ++bi) {
                        const BlobCenter& bc = blobs[static_cast<size_t>(bi)];
                        const double bx =
                            (0.5 + (bc.x / aspect) * sx + clipXform.posXNorm) * width;
                        const double by = (0.5 + bc.y * sy + clipXform.posYNorm) * height;
                        const double baseR = std::sqrt(bc.r2) * height;
                        for (int k = 0; k < dropsPerBlob; ++k) {
                            const uint32_t hsh = static_cast<uint32_t>(
                                bi * 977u + k * 131u + static_cast<uint32_t>(std::fabs(
                                    std::sin(time * speed * (0.6 + k * 0.17) + k)) * 1000.0));
                            const double ang = 6.2831853 * popHash01(hsh + 11u) +
                                               time * speed * (0.25 + 0.1 * k);
                            const double dist = baseR * (1.25 + 0.85 * popHash01(hsh + 23u));
                            const double rr = minDim * (0.008 + 0.022 * popHash01(hsh + 37u));
                            const QPointF p(bx + std::cos(ang) * dist, by + std::sin(ang) * dist);
                            QColor dc = dropColor;
                            dc.setAlphaF(0.92);
                            painter.setBrush(dc);
                            painter.setPen(QPen(QColor(8, 8, 10), std::max(1.5, minDim * 0.0045)));
                            painter.drawEllipse(p, rr, rr);
                            if (k % 2 == 0) {
                                painter.setPen(Qt::NoPen);
                                painter.setBrush(QColor(255, 255, 255, 210));
                                painter.drawEllipse(QPointF(p.x() - rr * 0.25, p.y() - rr * 0.25),
                                                    rr * 0.28, rr * 0.28);
                            }
                        }
                    }
                }
            } else if (node.type == "switcher") {
                const QString mode = paramString(params, "mode", "bpm_cycle");
                const float opacity = clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f);
                const char* kPorts[4] = {"in1", "in2", "in3", "in4"};
                std::array<const QImage*, 4> allInputs{};
                std::array<const QImage*, 4> activeInputs{};
                int activeCount = 0;
                const auto nodeIt = compiled.inputs.find(index);
                for (int k = 0; k < 4; ++k) {
                    allInputs[static_cast<size_t>(k)] = inputImagePtr(kPorts[k]);
                    if (nodeIt != compiled.inputs.end() &&
                        nodeIt->second.find(kPorts[k]) != nodeIt->second.end()) {
                        activeInputs[static_cast<size_t>(activeCount++)] =
                            allInputs[static_cast<size_t>(k)];
                    }
                }
                if (activeCount == 0) {
                    activeInputs[0] = allInputs[0];
                    activeCount = 1;
                }

                painter.setOpacity(opacity);
                if (mode == QStringLiteral("stack_4_add") ||
                    mode == QStringLiteral("stack_4_screen")) {
                    if (mode == QStringLiteral("stack_4_add"))
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    else
                        painter.setCompositionMode(QPainter::CompositionMode_Screen);
                    for (int k = 0; k < 4; ++k) {
                        if (allInputs[static_cast<size_t>(k)] &&
                            !allInputs[static_cast<size_t>(k)]->isNull())
                            painter.drawImage(0, 0, *allInputs[static_cast<size_t>(k)]);
                    }
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                } else if (mode == QStringLiteral("quad_split")) {
                    const int hw = width / 2;
                    const int hh = height / 2;
                    const QRect targets[4] = {QRect(0, 0, hw, hh), QRect(hw, 0, width - hw, hh),
                                              QRect(0, hh, hw, height - hh),
                                              QRect(hw, hh, width - hw, height - hh)};
                    for (int k = 0; k < 4; ++k) {
                        if (allInputs[static_cast<size_t>(k)] &&
                            !allInputs[static_cast<size_t>(k)]->isNull())
                            painter.drawImage(targets[k], *allInputs[static_cast<size_t>(k)]);
                    }
                } else if (mode == QStringLiteral("manual_select")) {
                    const int sel = std::clamp(
                        static_cast<int>(std::lround(evalParam("select", 1.0f))) - 1, 0, 3);
                    if (allInputs[static_cast<size_t>(sel)] &&
                        !allInputs[static_cast<size_t>(sel)]->isNull())
                        painter.drawImage(0, 0, *allInputs[static_cast<size_t>(sel)]);
                } else {
                    // BPM Auto-Cycle with optional crossfade transition
                    const double div = std::max(0.25, static_cast<double>(evalParam("division", 2.0f)));
                    const double cyclePos = std::max(0.0, beat) / div;
                    const int curIdx = static_cast<int>(std::floor(cyclePos)) % activeCount;
                    const int nextIdx = (curIdx + 1) % activeCount;
                    const double frac = cyclePos - std::floor(cyclePos);
                    const double trans = clamp(evalParam("transition", 0.35f), 0.0f, 0.95f);

                    if (activeInputs[static_cast<size_t>(curIdx)] &&
                        !activeInputs[static_cast<size_t>(curIdx)]->isNull()) {
                        painter.drawImage(0, 0, *activeInputs[static_cast<size_t>(curIdx)]);
                    }
                    if (activeCount > 1 && trans > 0.01 && frac > (1.0 - trans)) {
                        const double fade = (frac - (1.0 - trans)) / trans;
                        painter.setOpacity(opacity * fade);
                        if (activeInputs[static_cast<size_t>(nextIdx)] &&
                            !activeInputs[static_cast<size_t>(nextIdx)]->isNull()) {
                            painter.drawImage(0, 0, *activeInputs[static_cast<size_t>(nextIdx)]);
                        }
                    }
                }
                painter.setOpacity(1.0);
            }
            painter.end();
            producedPtr = &output;
        }

        pool.nodeOutputs[index] = producedPtr ? producedPtr : &pool.emptyImage;
        lastVisualPtr = pool.nodeOutputs[index];
        // Generic Alpha parameter for all visual modules without a dedicated opacity
        // control: multiply the node's output alpha (premultiplied RGBA) by `alpha`.
        if (producedPtr && spec && spec->domain == core::NodeDomain::Visual &&
            node.type != "output" && node.type != "clip_output") {
            const float alpha = clamp(evalParam("alpha", 1.0f), 0.0f, 1.0f);
            if (alpha < 0.9995f) {
                QImage& slot = pool.slotImages[index];
                if (producedPtr != &slot) slot = producedPtr->copy();
                if (slot.format() != QImage::Format_ARGB32_Premultiplied)
                    slot = slot.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                for (int y = 0; y < slot.height(); ++y) {
                    QRgb* line = reinterpret_cast<QRgb*>(slot.scanLine(y));
                    for (int x = 0; x < slot.width(); ++x) {
                        const QRgb px = line[x];
                        line[x] = qRgba(
                            static_cast<int>(std::lround(qRed(px) * alpha)),
                            static_cast<int>(std::lround(qGreen(px) * alpha)),
                            static_cast<int>(std::lround(qBlue(px) * alpha)),
                            static_cast<int>(std::lround(qAlpha(px) * alpha)));
                    }
                }
                producedPtr = &slot;
                pool.nodeOutputs[index] = producedPtr;
                lastVisualPtr = producedPtr;
            }
        }
        if (step.cacheable && nodeCacheAllowed && producedPtr) {
            pool.nodeCacheValid[index] = 1;
            pool.nodeCacheExternal[index] =
                (producedPtr == &pool.externalImages[index]) ? 1 : 0;
        }
    }
    const QImage* chosen = foundOutput ? resultPtr : lastVisualPtr;
    const QImage* finalImage = (chosen && !chosen->isNull()) ? chosen : &pool.emptyImage;
    if (finalImage->isNull()) return pool.emptyImage;

    if (!vectorFinal) {
        const float posX = clipTransform.posXNorm;
        const float posY = clipTransform.posYNorm;
        const float sx = clipTransform.scaleX;
        const float sy = clipTransform.scaleY;
        const float rot = clipTransform.rotationDeg;
        const bool identity = std::fabs(posX) < 1e-5f && std::fabs(posY) < 1e-5f &&
                              std::fabs(sx - 1.0f) < 1e-5f &&
                              std::fabs(sy - 1.0f) < 1e-5f && std::fabs(rot) < 1e-4f;
        if (identity) return *finalImage;

        QImage& canvas = pool.clipTransformImage;
        if (canvas.isNull() || canvas.width() != width || canvas.height() != height) {
            canvas = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        }
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

        // Match the ordinary scene-item transform (applyClipBounds): the alignment point
        // (anchor) sits at the rect's matching corner/edge and is also the rotation/scale
        // pivot, while position and scale stay derived from the clip's centred rect.
        const double ax = static_cast<double>(std::clamp(clipTransform.anchorX, -1.0f, 1.0f));
        const double ay = static_cast<double>(std::clamp(clipTransform.anchorY, -1.0f, 1.0f));
        const double outW = std::fabs(static_cast<double>(sx)) * width;
        const double outH = std::fabs(static_cast<double>(sy)) * height;
        const double pivotX = width * 0.5 + static_cast<double>(posX) * width + ax * outW * 0.5;
        const double pivotY = height * 0.5 + static_cast<double>(posY) * height + ay * outH * 0.5;
        const double anchorInX = (ax + 1.0) * 0.5 * width;
        const double anchorInY = (ay + 1.0) * 0.5 * height;

        painter.translate(pivotX, pivotY);
        if (std::fabs(rot) > 1e-4f) painter.rotate(static_cast<double>(rot));
        painter.scale(static_cast<double>(sx), static_cast<double>(sy));
        painter.translate(-anchorInX, -anchorInY);
        painter.drawImage(0, 0, *finalImage);
        painter.end();
        return canvas;
    }

    return *finalImage;
}

// --- audio graph ----------------------------------------------------------

// --- OBS source -----------------------------------------------------------

struct NodeAudioGraphSnapshot {
    std::shared_ptr<const CompiledGraph> compiled;
    uint64_t version = 0;
    // Audio-thread-owned runtime state, prebuilt on the publisher thread so the 48 kHz
    // callback never allocates engines, plan vectors or state arrays on graph changes.
    std::vector<AudioNodeState> states;
    PreparedAudioPlan plan;
};

struct NodeGraphSource {
    obs_source_t* source = nullptr;

    std::mutex graphMutex;
    std::shared_ptr<const CompiledGraph> compiled;
    std::string graphText;
    std::string lastParamPatch; ///< guarded by graphMutex; skips identical patch updates
    std::atomic<int> width{kDefaultWidth};
    std::atomic<int> height{kDefaultHeight};
    std::atomic<double> bpm{120.0};
    std::atomic<uint64_t> clipId{0};
    std::atomic<double> rate{1.0};
    std::atomic<bool> playing{true};

    std::atomic<double> videoTime{0.0};
    std::atomic<double> audioTime{0.0};
    std::atomic<double> audioBeat{0.0};
    std::atomic<bool> audioClockValid{false};
    std::atomic<int64_t> audioLastNs{0};
    // Video thread writes, media callbacks may reset: integrates musical seconds from the
    // master beat so BPM changes stay phase-continuous for free-running visual nodes.
    std::atomic<double> lastVideoBeat{0.0};
    std::atomic<bool> videoBeatValid{false};

    std::atomic<uint64_t> graphVersion{0};
    std::atomic<bool> staticVisual{false};
    std::atomic<bool> hasAudioOrMidi{false};
    std::atomic<bool> frameDirty{true};
    std::atomic<bool> textureDirty{true};
    std::atomic<float> clipPosXNorm{0.0f};
    std::atomic<float> clipPosYNorm{0.0f};
    std::atomic<float> clipScaleX{1.0f};
    std::atomic<float> clipScaleY{1.0f};
    std::atomic<float> clipRotationDeg{0.0f};
    std::atomic<float> clipAnchorX{0.0f};
    std::atomic<float> clipAnchorY{0.0f};

    std::mutex clipMidiMutex;
    std::shared_ptr<const core::MidiClipData> clipMidi;
    std::atomic<const core::MidiClipData*> audioClipMidiRaw{nullptr};
    std::vector<std::pair<std::shared_ptr<const core::MidiClipData>, uint64_t>> retiredMidi;

    LiveAudioTelemetry audioTelemetry;
    std::thread audioThread;
    std::atomic<bool> audioQuit{false};

    // Lock-free snapshots consumed by the 48 kHz audio thread. Old snapshots stay alive
    // for two block boundaries after replacement via the retired lists.
    std::shared_ptr<NodeAudioGraphSnapshot> audioSnapshot;
    std::atomic<NodeAudioGraphSnapshot*> audioSnapshotRaw{nullptr};
    std::vector<std::pair<std::shared_ptr<NodeAudioGraphSnapshot>, uint64_t>>
        retiredSnapshots;
    std::atomic<uint64_t> audioBlockCount{0};
    std::atomic<bool> audioConsumerActive{false};
    std::atomic<float> audioGain{1.0f};
    std::atomic<float> audioPan{0.0f};
    std::atomic<bool> audioMixActive{true};
    // Audio-thread only: block-ramped gain/pan to remove zipper steps while dragging sliders.
    float audioRampGainL = 1.0f;
    float audioRampGainR = 1.0f;
    bool audioRampInit = false;
    NodeGraphAudioProducer audioProducer{};
    std::atomic<bool> audioProducerRegistered{false};
    std::vector<float> audioScratchL;
    std::vector<float> audioScratchR;

    // Graphics side (video thread).
    VisualRenderPool visualPool;
    const QImage* lastFramePtr = nullptr;
    QImage noiseTile;
    gs_texture_t* texture = nullptr;
    int textureWidth = 0;
    int textureHeight = 0;
    double visualTime = 0.0;

    std::atomic<int> loggedError{0};
};

void sendClockControl(NodeGraphSource* data, const uint8_t* bytes, size_t length) {
    if (!data) return;
    std::shared_ptr<const CompiledGraph> compiled;
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        compiled = data->compiled;
    }
    if (!compiled) return;
    std::vector<std::string> devices;
    for (const core::NodeGraphNode& node : compiled->graph.nodes) {
        if (node.type != "midi_clock_out" || !node.data.is_object()) continue;
        const std::string device = node.data.value("device", std::string());
        if (device.empty()) continue;
        if (std::find(devices.begin(), devices.end(), device) != devices.end()) continue;
        devices.push_back(device);
        MidiOutput::instance().send(device, bytes, length, 0.0);
    }
}

void audioThreadMain(NodeGraphSource* data);
void nodeGraphAudioProducerThunk(void* user, float* mixLeft, float* mixRight, int frames,
                                 double masterBeat, double masterBpm, bool transportPaused);

std::shared_ptr<NodeAudioGraphSnapshot> makePreparedAudioSnapshot(
    const std::shared_ptr<const CompiledGraph>& compiled, uint64_t version) {
    auto snapshot = std::make_shared<NodeAudioGraphSnapshot>();
    snapshot->compiled = compiled;
    snapshot->version = version;
    const size_t nodeCount = compiled ? compiled->graph.nodes.size() : 0;
    snapshot->states.resize(nodeCount);
    if (compiled) prepareAudioPlan(*compiled, version, snapshot->states, snapshot->plan);
    snapshot->plan.values.assign(nodeCount, 0.0f);
    snapshot->plan.valuesRight.assign(nodeCount, 0.0f);
    snapshot->plan.blockPeaks.assign(nodeCount, 0.0f);
    snapshot->plan.midiOutEvents.reserve(256);
    snapshot->plan.seqScratchIn.reserve(512);
    snapshot->plan.seqScratchOut.reserve(512);
    return snapshot;
}

void installAudioSnapshotLocked(NodeGraphSource* data,
                                std::shared_ptr<NodeAudioGraphSnapshot> snapshot) {
    if (data->audioSnapshot) {
        data->retiredSnapshots.emplace_back(
            std::move(data->audioSnapshot),
            data->audioBlockCount.load(std::memory_order_relaxed));
    }
    data->audioSnapshot = std::move(snapshot);
    data->audioSnapshotRaw.store(data->audioSnapshot.get(), std::memory_order_release);
    const uint64_t nowBlock = data->audioBlockCount.load(std::memory_order_relaxed);
    const bool consumerActive = data->audioConsumerActive.load(std::memory_order_relaxed);
    auto& retired = data->retiredSnapshots;
    retired.erase(
        std::remove_if(retired.begin(), retired.end(),
                       [&](const auto& entry) {
                           return !consumerActive || nowBlock - entry.second >= 2;
                       }),
        retired.end());
}

void resetNodeGraphAudioRuntime(NodeGraphSource* data) {
    if (!data) return;
    std::lock_guard<std::mutex> lock(data->graphMutex);
    if (!data->audioSnapshot || !data->audioSnapshot->compiled) return;
    auto snapshot =
        makePreparedAudioSnapshot(data->audioSnapshot->compiled, data->audioSnapshot->version);
    installAudioSnapshotLocked(data, std::move(snapshot));
}

void compileAndStore(NodeGraphSource* data, const std::string& text, bool force = false) {
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (!force && !text.empty() && text == data->graphText) return;
        data->graphText = text;
        data->lastParamPatch.clear();
    }

    NodeGraph graph;
    if (!text.empty()) {
        const core::json parsed = core::json::parse(text, nullptr, false);
        if (parsed.is_discarded()) {
            if (data->loggedError.fetch_add(1) == 0)
                std::fprintf(stderr, "rona-nodes: invalid graph JSON\n");
            return;
        }
        std::string error;
        graph = NodeGraph::fromJson(parsed, &error);
    } else {
        graph = NodeGraph::createDefault();
    }

    auto compiled = std::make_shared<CompiledGraph>();
    std::string error;
    if (!core::compileNodeGraph(graph, *compiled, &error)) {
        if (data->loggedError.fetch_add(1) == 0)
            std::fprintf(stderr, "rona-nodes: %s\n", error.c_str());
        return;
    }

    bool hasAudioOrMidi = false;
    for (const core::NodeGraphNode& node : graph.nodes) {
        if (node.type == "audio_output" || node.type == "midi_out" ||
            node.type == "midi_clock_out" || node.type == "midi_in" ||
            node.type == "midi_layer") {
            hasAudioOrMidi = true;
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        const uint64_t newVersion = data->graphVersion.load(std::memory_order_relaxed) + 1;
        auto snapshot = makePreparedAudioSnapshot(compiled, newVersion);
        data->compiled = std::move(compiled);
        installAudioSnapshotLocked(data, std::move(snapshot));
        data->graphVersion.store(newVersion, std::memory_order_release);
    }
    data->hasAudioOrMidi.store(hasAudioOrMidi);
    if (!hasAudioOrMidi) data->audioClockValid.store(false);
    data->staticVisual.store(core::nodeGraphIsStatic(graph));
    data->frameDirty.store(true);
    data->textureDirty.store(true);
    data->loggedError.store(0);
}

/// Applies a lightweight parameter-only update from the clip panel's modulation stream.
/// Avoids reparsing/recompiling the whole graph JSON at 30 Hz: the topology is unchanged,
/// only exposed node parameter values moved. A fresh CompiledGraph keeps render/audio
/// snapshots immutable while they are in flight.
void applyParamPatch(NodeGraphSource* data, const std::string& text) {
    if (!data || text.empty()) return;
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (data->lastParamPatch == text) return;
    }
    const core::json patch = core::json::parse(text, nullptr, false);
    if (patch.is_discarded() || !patch.is_object()) return;

    for (int attempt = 0; attempt < 2; ++attempt) {
        std::shared_ptr<const CompiledGraph> base;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            if (data->lastParamPatch == text) return;
            base = data->compiled;
        }
        if (!base) return;
        auto next = std::make_shared<CompiledGraph>(*base);
        bool anyChanged = false;
        for (auto nodeIt = patch.begin(); nodeIt != patch.end(); ++nodeIt) {
            if (!nodeIt.value().is_object()) continue;
            uint32_t nodeId = 0;
            try {
                nodeId = static_cast<uint32_t>(std::stoul(nodeIt.key()));
            } catch (...) {
                continue;
            }
            core::NodeGraphNode* node = next->graph.findNode(nodeId);
            if (!node) continue;
            for (auto paramIt = nodeIt.value().begin(); paramIt != nodeIt.value().end();
                 ++paramIt) {
                const core::json& value = paramIt.value();
                if (value.is_number()) {
                    node->params[paramIt.key()] = value.get<double>();
                    anyChanged = true;
                } else if (value.is_boolean()) {
                    node->params[paramIt.key()] = value.get<bool>();
                    anyChanged = true;
                } else if (value.is_string()) {
                    // Choice/text/color params (e.g. 3D tone-map, clear color, glTF path)
                    // are evaluated from node.params at render time, so a string patch
                    // applies without recreating the source.
                    node->params[paramIt.key()] = value.get<std::string>();
                    anyChanged = true;
                }
            }
        }
        if (!anyChanged) {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            data->lastParamPatch = text;
            return;
        }

        const bool hasAudio = data->hasAudioOrMidi.load(std::memory_order_relaxed);
        bool published = false;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            // If a full graph compile landed while this patch was being prepared, rebuild the
            // patch from the new topology instead of replacing it with stale data.
            if (data->compiled != base) {
                if (attempt == 1) return;
                continue;
            }
            const uint64_t newVersion = data->graphVersion.load(std::memory_order_relaxed) + 1;
            data->compiled = next;
            if (hasAudio) {
                auto snapshot = makePreparedAudioSnapshot(next, newVersion);
                installAudioSnapshotLocked(data, std::move(snapshot));
            }
            data->graphVersion.store(newVersion, std::memory_order_release);
            data->lastParamPatch = text;
            published = true;
        }
        if (!published) continue;
        if (std::getenv("RONA_NODES_DEBUG")) {
            std::fprintf(stderr, "rona-nodes param-patch nodes=%zu bytes=%zu\n", patch.size(),
                         text.size());
        }
        data->staticVisual.store(core::nodeGraphIsStatic(next->graph));
        data->frameDirty.store(true);
        data->textureDirty.store(true);
        return;
    }
}

void applySettings(NodeGraphSource* data, obs_data_t* settings) {
    const char* graph = obs_data_get_string(settings, "graph");
    const char* patch = obs_data_get_string(settings, "param_patch");
    const std::string graphText = graph ? graph : std::string();
    const bool hasPatch = patch && patch[0];
    bool graphChanged = false;
    if (!graphText.empty()) {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        graphChanged = data->graphText != graphText;
    }
    // A full graph update must win over a stale `param_patch` left in the source's stored
    // settings (OBS keeps prior settings keys when a source is updated). Without this a
    // pinned-slider patch would make every later Node Editor edit re-apply the old patch
    // and ignore the new graph (camera/light changes appear to do nothing).
    if (!graphText.empty() && (!hasPatch || graphChanged))
        compileAndStore(data, graphText);
    else if (hasPatch)
        applyParamPatch(data, patch);
    else
        compileAndStore(data, graphText);

    int width = static_cast<int>(obs_data_get_int(settings, "width"));
    int height = static_cast<int>(obs_data_get_int(settings, "height"));
    if (width <= 0) width = kDefaultWidth;
    if (height <= 0) height = kDefaultHeight;
    width = std::clamp(width, 16, kMaxDimension);
    height = std::clamp(height, 16, kMaxDimension);
    data->width.store(width);
    data->height.store(height);
    data->frameDirty.store(true);
    data->textureDirty.store(true);

    const int speed = static_cast<int>(obs_data_get_int(settings, "speed_percent"));
    data->rate.store(speed > 0 ? static_cast<double>(speed) / 100.0 : 1.0);
    const double bpm = obs_data_get_double(settings, "bpm");
    if (obs_data_has_user_value(settings, "clip_id") ||
        obs_data_get_int(settings, "clip_id") > 0) {
        const long long clipId = obs_data_get_int(settings, "clip_id");
        if (clipId > 0) data->clipId.store(static_cast<uint64_t>(clipId), std::memory_order_relaxed);
    }
    data->bpm.store(bpm > 1.0 ? bpm : 120.0);
}

void* nodeCreate(obs_data_t* settings, obs_source_t* source) {
    auto* data = new NodeGraphSource;
    data->source = source;
    data->noiseTile = makeNoiseTile(0x51ED270Bu);
    applySettings(data, settings);
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (!data->compiled) {
            // applySettings compiles when graph is present; a brand-new source without
            // settings gets the default graph.
            data->graphText.clear();
        }
    }
    if (!data->compiled) compileAndStore(data, std::string(), true);
    data->audioProducer.user = data;
    data->audioProducer.render = +[](void* user, float* mixLeft, float* mixRight, int frames,
                                    double masterBeat, double masterBpm, bool transportPaused) {
        nodeGraphAudioProducerThunk(user, mixLeft, mixRight, frames, masterBeat, masterBpm,
                                    transportPaused);
    };
    data->audioScratchL.assign(static_cast<size_t>(kNodeGraphAudioBlockFrames), 0.0f);
    data->audioScratchR.assign(static_cast<size_t>(kNodeGraphAudioBlockFrames), 0.0f);
    data->audioConsumerActive.store(true, std::memory_order_release);
    if (render::AudioEngine::instance().registerNodeGraphAudio(&data->audioProducer)) {
        data->audioProducerRegistered.store(true, std::memory_order_release);
    } else {
        data->audioThread = std::thread(audioThreadMain, data);
    }
    return data;
}

void nodeDestroy(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->audioQuit.store(true);
    if (data->audioProducerRegistered.exchange(false, std::memory_order_acq_rel)) {
        render::AudioEngine::instance().unregisterNodeGraphAudio(&data->audioProducer);
    }
    if (data->audioThread.joinable()) data->audioThread.join();
    data->audioConsumerActive.store(false, std::memory_order_release);
    data->audioSnapshotRaw.store(nullptr, std::memory_order_release);
    data->audioClipMidiRaw.store(nullptr, std::memory_order_release);
    if (data->texture) {
        // Sources are released from arbitrary threads (UI, audio, deferred cleanup). A
        // gs_texture must be destroyed with the libobs graphics context held; otherwise
        // libobs-metal refuses the destroy ("called while not in a graphics context") and
        // leaks the GPU texture on every project switch.
        obs_enter_graphics();
        gs_texture_destroy(data->texture);
        obs_leave_graphics();
        data->texture = nullptr;
    }
    delete data;
}

void nodeUpdate(void* p, obs_data_t* settings) {
    if (!p || !settings) return;
    applySettings(static_cast<NodeGraphSource*>(p), settings);
}

uint32_t nodeWidth(void* p) {
    return p ? static_cast<uint32_t>(std::max(1, static_cast<NodeGraphSource*>(p)->width.load()))
             : kDefaultWidth;
}

uint32_t nodeHeight(void* p) {
    return p ? static_cast<uint32_t>(std::max(1, static_cast<NodeGraphSource*>(p)->height.load()))
             : kDefaultHeight;
}

void nodeTick(void* p, float seconds) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;

    const double rate = data->rate.load();
    if (!data->playing.load() || rate <= 0.0) return;

    const int64_t now = static_cast<int64_t>(os_gettime_ns());
    const int64_t lastAudio = data->audioLastNs.load();
    const bool audioRecent = data->audioClockValid.load() && lastAudio > 0 &&
                             now - lastAudio < 200000000ll;
    double time = data->videoTime.load();
    if (audioRecent) {
        // Follow the audio thread's master-beat phase; integrate musical seconds so a live
        // BPM change changes tempo without jumping free-running visual time.
        const double beat = data->audioBeat.load(std::memory_order_relaxed);
        const double bpm = std::max(20.0, data->bpm.load(std::memory_order_relaxed));
        const double lastBeat = data->lastVideoBeat.load(std::memory_order_relaxed);
        const bool wasValid = data->videoBeatValid.load(std::memory_order_relaxed);
        const double delta = beat - lastBeat;
        if (wasValid && delta >= 0.0 && delta < 4.0)
            time += delta * 60.0 / bpm;
        else
            time = beat * 60.0 / bpm;
        data->lastVideoBeat.store(beat, std::memory_order_relaxed);
        data->videoBeatValid.store(true, std::memory_order_relaxed);
        data->videoTime.store(time);
    } else {
        data->videoBeatValid.store(false, std::memory_order_relaxed);
        time += static_cast<double>(seconds) * rate;
        data->videoTime.store(time);
    }

    if (!data->staticVisual.load()) {
        data->frameDirty.store(true);
    }
}

void nodeRender(void* p, gs_effect_t*) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;

    const int targetW = data->width.load();
    const int targetH = data->height.load();
    const bool sizeChanged = !data->lastFramePtr || data->lastFramePtr->isNull() ||
                             data->lastFramePtr->width() != targetW ||
                             data->lastFramePtr->height() != targetH;

    if (data->frameDirty.exchange(false) || sizeChanged) {
        std::shared_ptr<const CompiledGraph> compiled;
        uint64_t version = 0;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            compiled = data->compiled;
            version = data->graphVersion.load(std::memory_order_relaxed);
        }
        if (compiled) {
            const double time = data->videoTime.load();
            const double bpm = std::max(20.0, data->bpm.load());
            const int64_t nowNs = static_cast<int64_t>(os_gettime_ns());
            const int64_t lastAudioNs = data->audioLastNs.load(std::memory_order_relaxed);
            const bool telemetryActive =
                data->audioClockValid.load(std::memory_order_relaxed) && lastAudioNs > 0 &&
                (nowNs - lastAudioNs) < 200000000ll;
            const double beat = telemetryActive ? data->audioBeat.load(std::memory_order_relaxed)
                                                : time * bpm / 60.0;

            ClipVectorTransform clipXform;
            clipXform.posXNorm = data->clipPosXNorm.load(std::memory_order_relaxed);
            clipXform.posYNorm = data->clipPosYNorm.load(std::memory_order_relaxed);
            clipXform.scaleX = data->clipScaleX.load(std::memory_order_relaxed);
            clipXform.scaleY = data->clipScaleY.load(std::memory_order_relaxed);
            clipXform.rotationDeg = data->clipRotationDeg.load(std::memory_order_relaxed);
            clipXform.anchorX = data->clipAnchorX.load(std::memory_order_relaxed);
            clipXform.anchorY = data->clipAnchorY.load(std::memory_order_relaxed);

            const QImage* framePtr = nullptr;
            {
                perf::ScopedTimer renderTimer(perf::Metric::VideoNodeRender);
                data->visualPool.clipId = data->clipId.load(std::memory_order_relaxed);
                framePtr = &renderVisual(*compiled, version, time, beat, targetW, targetH,
                                         data->noiseTile, data->visualPool, clipXform,
                                         &data->audioTelemetry, telemetryActive);
            }
            data->lastFramePtr = framePtr;
            data->visualTime = time;
            data->textureDirty.store(true, std::memory_order_relaxed);
        }
    }

    if (!data->lastFramePtr || data->lastFramePtr->isNull()) return;
    const QImage& frame = *data->lastFramePtr;
    const int width = frame.width();
    const int height = frame.height();
    if (!data->texture || data->textureWidth != width || data->textureHeight != height) {
        if (data->texture) gs_texture_destroy(data->texture);
        data->texture = gs_texture_create(static_cast<uint32_t>(width),
                                          static_cast<uint32_t>(height), GS_BGRA, 1, nullptr,
                                          GS_DYNAMIC);
        data->textureWidth = width;
        data->textureHeight = height;
    }
    if (!data->texture) return;
    if (data->textureDirty.load(std::memory_order_relaxed)) {
        perf::ScopedTimer uploadTimer(perf::Metric::VideoTextureUpload);
        gs_texture_set_image(data->texture, frame.constBits(), frame.bytesPerLine(), false);
        data->textureDirty.store(false, std::memory_order_relaxed);
    }

    gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    if (!effect) return;
    gs_eparam_t* image = gs_effect_get_param_by_name(effect, "image");
    gs_effect_set_texture(image, data->texture);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(data->texture, 0, static_cast<uint32_t>(width),
                       static_cast<uint32_t>(height));
}

void pushAudioBlock(NodeGraphSource* data, const float* left, const float* right,
                    uint64_t timestamp) {
    if (render::AudioEngine::instance().submitNodeGraphAudio(left, right, kNodeGraphAudioBlockFrames))
        return;
    struct obs_source_audio audio{};
    audio.data[0] = reinterpret_cast<const uint8_t*>(left);
    audio.data[1] = reinterpret_cast<const uint8_t*>(right);
    audio.frames = kNodeGraphAudioBlockFrames;
    audio.samples_per_sec = 48000;
    audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
    audio.speakers = SPEAKERS_STEREO;
    audio.timestamp = timestamp;
    obs_source_output_audio(data->source, &audio);
}

/// Renders one block (up to 512 frames) into the source-owned scratch buffers using only
/// lock-free snapshots whose runtime plan was prebuilt off the audio thread. Returns true
/// when the graph produced audio on this block.
bool renderNodeGraphScratch(NodeGraphSource* data, int frames, double masterBeat = -1.0,
                           double masterBpm = 0.0, bool transportPaused = false) {
    if (!data || frames <= 0) return false;
    const int blockFrames = std::min(frames, kNodeGraphAudioBlockFrames);
    const bool sourceLive = !data->source || obs_source_showing(data->source) ||
                            obs_source_active(data->source);
    if (!sourceLive || !data->hasAudioOrMidi.load(std::memory_order_relaxed)) {
        data->audioClockValid.store(false, std::memory_order_relaxed);
        return false;
    }
    NodeAudioGraphSnapshot* snapshot =
        data->audioSnapshotRaw.load(std::memory_order_acquire);
    if (!snapshot || !snapshot->compiled) return false;

    const double rate = data->rate.load(std::memory_order_relaxed);
    if (!data->playing.load(std::memory_order_relaxed) || rate <= 0.0) return false;
    if (transportPaused) {
        // Transport Pause freezes the master beat; the host also pauses the source so the
        // visual clock holds its last frame.
        return false;
    }
    const CompiledGraph& compiled = *snapshot->compiled;
    const core::MidiClipData* clipMidi = data->audioClipMidiRaw.load(std::memory_order_acquire);
    const bool synced = masterBeat >= 0.0 && masterBpm > 1.0;
    double bpm = data->bpm.load(std::memory_order_relaxed);
    double time = data->audioTime.load(std::memory_order_relaxed);
    double localBeat = 0.0;
    if (synced) {
        // AV templates (and every node graph with audio) run on the sample-accurate master
        // beat grid: beat N always lands on master beat N, regardless of trigger time.
        bpm = masterBpm;
        data->bpm.store(bpm, std::memory_order_relaxed);
        localBeat = std::max(0.0, masterBeat) * rate;
        time = localBeat * 60.0 / bpm;
    } else {
        if (!data->audioClockValid.load(std::memory_order_relaxed))
            time = data->videoTime.load(std::memory_order_relaxed);
        localBeat = time * bpm / 60.0;
    }
    renderAudioBlock(compiled, snapshot->version, snapshot->states, snapshot->plan, time, bpm,
                     rate, 48000, static_cast<size_t>(blockFrames), data->audioScratchL,
                     data->audioScratchR, &data->audioTelemetry, clipMidi);
    const double endTime =
        time + static_cast<double>(blockFrames) * rate / 48000.0;
    const double endBeat =
        localBeat + static_cast<double>(blockFrames) * rate * (bpm / 60.0) / 48000.0;
    data->audioTime.store(endTime, std::memory_order_relaxed);
    data->audioBeat.store(endBeat, std::memory_order_relaxed);
    data->audioClockValid.store(true, std::memory_order_relaxed);
    data->audioLastNs.store(static_cast<int64_t>(os_gettime_ns()), std::memory_order_relaxed);
    return true;
}

void logNodeAudioBlockIfRequested(const std::vector<float>& left, int frames) {
    static const bool logAudio = std::getenv("RONA_NODES_AUDIO_LOG") != nullptr;
    if (!logAudio) return;
    static std::atomic<int> blocks{0};
    const int block = blocks.fetch_add(1);
    if (block % 48 != 0) return;
    const int count = std::min(frames, static_cast<int>(left.size()));
    if (count <= 0) return;
    float peak = 0.0f;
    double sum = 0.0;
    int crossings = 0;
    float previous = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float sample = left[static_cast<size_t>(i)];
        peak = std::max(peak, std::fabs(sample));
        sum += static_cast<double>(sample) * sample;
        if ((previous < 0.0f && sample >= 0.0f) || (previous > 0.0f && sample <= 0.0f))
            ++crossings;
        previous = sample;
    }
    const double rms = std::sqrt(sum / static_cast<double>(count));
    const double hz = static_cast<double>(crossings) * 48000.0 /
                      (2.0 * static_cast<double>(count));
    std::fprintf(stderr, "rona-nodes audio block=%d peak=%.3f rms=%.3f hz~%.1f\n", block, peak,
                 rms, hz);
}

void recordNodeAudioPerf(const std::chrono::steady_clock::time_point& start, bool produced,
                         const std::vector<float>& left, const std::vector<float>& right,
                         int frames) {
    if (!produced || !perf::perf().enabled()) return;
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    const int count =
        std::min({frames, static_cast<int>(left.size()), static_cast<int>(right.size())});
    if (count <= 0) return;
    const double deadlineMs = static_cast<double>(count) * 1000.0 / 48000.0;
    perf::perf().record(perf::Metric::AudioNodeBlock, ms);
    if (ms > deadlineMs) perf::perf().addAudioXrun();
    float peak = 0.0f;
    double sum = 0.0;
    for (int i = 0; i < count; ++i) {
        const size_t idx = static_cast<size_t>(i);
        peak = std::max(peak, std::max(std::fabs(left[idx]), std::fabs(right[idx])));
        sum += static_cast<double>(left[idx]) * left[idx] +
               static_cast<double>(right[idx]) * right[idx];
    }
    perf::perf().updateAudioLevels(
        peak, static_cast<float>(std::sqrt(sum / (2.0 * static_cast<double>(count)))));
}

/// Called synchronously on the AudioEngine mixer thread: renders the node graph and adds
/// its gain/pan-scaled output directly into the shared mix block.
void nodeGraphAudioProducerThunk(void* user, float* mixLeft, float* mixRight, int frames,
                                 double masterBeat, double masterBpm, bool transportPaused) {
    auto* data = static_cast<NodeGraphSource*>(user);
    if (!data || !mixLeft || !mixRight || frames <= 0) return;
    const int n = std::min(frames, kNodeGraphAudioBlockFrames);
    const bool perfOn = perf::perf().enabled();
    const auto start =
        perfOn ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const bool produced =
        renderNodeGraphScratch(data, n, masterBeat, masterBpm, transportPaused);
    recordNodeAudioPerf(start, produced, data->audioScratchL, data->audioScratchR, n);
    if (produced) logNodeAudioBlockIfRequested(data->audioScratchL, n);
    if (produced && data->audioMixActive.load(std::memory_order_relaxed)) {
        const float gain = data->audioGain.load(std::memory_order_relaxed);
        const float pan = std::clamp(data->audioPan.load(std::memory_order_relaxed), -1.0f, 1.0f);
        const float targetL = gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
        const float targetR = gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
        if (!data->audioRampInit) {
            data->audioRampGainL = targetL;
            data->audioRampGainR = targetR;
            data->audioRampInit = true;
        }
        const float stepL = (targetL - data->audioRampGainL) / static_cast<float>(n);
        const float stepR = (targetR - data->audioRampGainR) / static_cast<float>(n);
        float curL = data->audioRampGainL;
        float curR = data->audioRampGainR;
        for (int i = 0; i < n; ++i) {
            mixLeft[i] += data->audioScratchL[static_cast<size_t>(i)] * curL;
            mixRight[i] += data->audioScratchR[static_cast<size_t>(i)] * curR;
            curL += stepL;
            curR += stepR;
        }
        data->audioRampGainL = targetL;
        data->audioRampGainR = targetR;
    } else if (!produced) {
        // Keep the ramp target fresh while paused; next audible block starts smoothly.
        data->audioRampInit = false;
    }
    data->audioBlockCount.fetch_add(1, std::memory_order_release);
}

/// Fallback path used only when the AudioEngine mixer is unavailable: one paced thread per
/// source pushes 512-frame blocks as an OBS audio stream. In normal production the mixer
/// thread calls `nodeGraphAudioProducerThunk` directly and this thread is never started.
void audioThreadMain(NodeGraphSource* data) {
    constexpr double kSampleRate = 48000.0;
    auto next = std::chrono::steady_clock::now();
    uint64_t timestamp = os_gettime_ns();

    while (!data->audioQuit.load(std::memory_order_relaxed)) {
        const bool perfOn = perf::perf().enabled();
        const auto start =
            perfOn ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        bool produced = renderNodeGraphScratch(data, kNodeGraphAudioBlockFrames);
        if (!produced) {
            std::fill(data->audioScratchL.begin(), data->audioScratchL.end(), 0.0f);
            std::fill(data->audioScratchR.begin(), data->audioScratchR.end(), 0.0f);
        }
        recordNodeAudioPerf(start, produced, data->audioScratchL, data->audioScratchR,
                            kNodeGraphAudioBlockFrames);
        if (produced) logNodeAudioBlockIfRequested(data->audioScratchL, kNodeGraphAudioBlockFrames);
        pushAudioBlock(data, data->audioScratchL.data(), data->audioScratchR.data(), timestamp);
        data->audioBlockCount.fetch_add(1, std::memory_order_release);

        timestamp += static_cast<uint64_t>(kNodeGraphAudioBlockFrames) * 1000000000ull /
                     static_cast<uint64_t>(kSampleRate);
        next += std::chrono::microseconds(static_cast<long long>(kNodeGraphAudioBlockFrames) *
                                          1000000ll / static_cast<long long>(kSampleRate));
        const auto now = std::chrono::steady_clock::now();
        if (next < now - std::chrono::milliseconds(200)) next = now;
        std::this_thread::sleep_until(next);
    }
}

void resetNodeGraphBeatClock(NodeGraphSource* data) {
    data->audioBeat.store(0.0);
    data->lastVideoBeat.store(0.0, std::memory_order_relaxed);
    data->videoBeatValid.store(false, std::memory_order_relaxed);
}

void nodeRestart(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->videoTime.store(0.0);
    data->audioTime.store(0.0);
    resetNodeGraphBeatClock(data);
    data->audioClockValid.store(false);
    data->audioLastNs.store(0);
    resetNodeGraphAudioRuntime(data);
    data->playing.store(true);
}

void nodePlayPause(void* p, bool pause) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const bool wasPlaying = data->playing.exchange(!pause);
    if (pause && wasPlaying) {
        const uint8_t stop = 0xFC;
        sendClockControl(data, &stop, 1);
    } else if (!pause && !wasPlaying) {
        const uint8_t resume = 0xFB;
        sendClockControl(data, &resume, 1);
    }
}

void nodeStop(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const bool wasPlaying = data->playing.exchange(false);
    if (wasPlaying) {
        const uint8_t stop = 0xFC;
        sendClockControl(data, &stop, 1);
    }
    data->videoTime.store(0.0);
    data->audioTime.store(0.0);
    resetNodeGraphBeatClock(data);
    data->audioClockValid.store(false);
    resetNodeGraphAudioRuntime(data);
}

int64_t nodeDuration(void*) { return 0; }

int64_t nodeTime(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return 0;
    return static_cast<int64_t>(std::llround(data->videoTime.load() * 1000.0));
}

void nodeSetTime(void* p, int64_t milliseconds) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const double seconds = static_cast<double>(milliseconds) / 1000.0;
    data->videoTime.store(seconds);
    data->audioTime.store(seconds);
    resetNodeGraphBeatClock(data);
    data->audioClockValid.store(false);
    resetNodeGraphAudioRuntime(data);

    const double beats = seconds * data->bpm.load() / 60.0;
    const int sixteenths =
        std::clamp(static_cast<int>(std::lround(beats * 4.0)), 0, 16383);
    const uint8_t spp[3] = {0xF2, static_cast<uint8_t>(sixteenths & 0x7F),
                            static_cast<uint8_t>((sixteenths >> 7) & 0x7F)};
    sendClockControl(data, spp, 3);
}

const char* nodeName(void*) { return "Rona Nodes"; }

const obs_source_info kNodeGraphInfo = [] {
    obs_source_info info{};
    info.id = "rona_nodes";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
                        OBS_SOURCE_CONTROLLABLE_MEDIA;
    info.get_name = nodeName;
    info.create = nodeCreate;
    info.destroy = nodeDestroy;
    info.update = nodeUpdate;
    info.get_width = nodeWidth;
    info.get_height = nodeHeight;
    info.video_tick = nodeTick;
    info.video_render = nodeRender;
    info.media_restart = nodeRestart;
    info.media_play_pause = nodePlayPause;
    info.media_stop = nodeStop;
    info.media_get_duration = nodeDuration;
    info.media_get_time = nodeTime;
    info.media_set_time = nodeSetTime;
    return info;
}();

} // namespace

void registerNodeGraphSource() { obs_register_source(&kNodeGraphInfo); }

namespace {
struct PreviewGraphicsPool {
    VisualRenderPool pool;
    QImage noiseTile = makeNoiseTile(0x51ED270Bu);
};
PreviewGraphicsPool& sharedPreviewGraphicsPool() {
    static PreviewGraphicsPool preview;
    return preview;
}
std::mutex& sharedPreviewGraphicsPoolMutex() {
    static std::mutex mutex;
    return mutex;
}
} // namespace

void releaseNodeGraphPreviewFeeds() {
    std::lock_guard<std::mutex> lock(sharedPreviewGraphicsPoolMutex());
    sharedPreviewGraphicsPool().pool.videoFeeds.clear();
}

struct NodeGraphFrameRenderer::Impl {
    VisualRenderPool pool;
    QImage noiseTile = makeNoiseTile(0x51ED270Bu);
};

NodeGraphFrameRenderer::NodeGraphFrameRenderer() : impl_(std::make_unique<Impl>()) {}

NodeGraphFrameRenderer::~NodeGraphFrameRenderer() = default;

bool NodeGraphFrameRenderer::render(const core::CompiledGraph& compiled,
                                    uint64_t graphVersion, double time, double beat,
                                    int width, int height, QImage& output) {
    output = QImage();
    if (!impl_ || width <= 0 || height <= 0 || compiled.graph.nodes.empty()) return false;

    uint64_t topology = 1469598103934665603ull;
    auto mix = [&](uint64_t value) {
        topology ^= value + 0x9E3779B97F4A7C15ull + (topology << 6) + (topology >> 2);
    };
    mix(compiled.graph.nodes.size());
    for (const core::NodeGraphNode& node : compiled.graph.nodes) {
        mix(node.id);
        for (unsigned char ch : node.type) mix(ch);
    }
    for (const core::NodeGraphCable& cable : compiled.graph.cables) {
        mix(cable.from);
        mix(cable.to);
    }
    const uint64_t planVersion = graphVersion ^ topology;

    const ClipVectorTransform identity;
    const QImage& finalRef =
        renderVisual(compiled, planVersion, time, beat, width, height, impl_->noiseTile,
                     impl_->pool, identity, nullptr, false, false);

    bool anyVisual = false;
    const size_t n = compiled.graph.nodes.size();
    for (size_t idx = 0; idx < n && idx < impl_->pool.nodeOutputs.size(); ++idx) {
        const core::NodeGraphNode& node = compiled.graph.nodes[idx];
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Visual) continue;
        if (node.type == "frame") continue;
        const QImage* imagePtr = impl_->pool.nodeOutputs[idx];
        if (!imagePtr || imagePtr->isNull()) continue;
        anyVisual = true;
        break;
    }
    if (!anyVisual || finalRef.isNull()) return false;

    // Keep transparency: CookJob bakes with HAP Alpha so the cooked clip composites over
    // other layers exactly like the live graph. `finalRef` lives in the reusable render pool,
    // so always return a detached copy.
    if (finalRef.format() == QImage::Format_ARGB32_Premultiplied) {
        output = finalRef.copy();
    } else {
        QImage canvas(width, height, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        painter.drawImage(0, 0, finalRef);
        painter.end();
        output = std::move(canvas);
    }
    return true;
}

bool renderNodeGraphPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                            double time, double beat, int width, int height, QImage& output,
                            std::unordered_map<uint32_t, QImage>& nodeImages) {
    if (width <= 0 || height <= 0 || compiled.graph.nodes.empty()) return false;

    // Reuse a single preview pool across frames so engine state (sequencers, noise tile) is
    // not rebuilt on every thumbnail tick. The plan version folds the compiled graph address
    // and a cheap topology hash into the caller's revision so two editors cannot collide.
    uint64_t topology = 1469598103934665603ull;
    auto mix = [&](uint64_t value) {
        topology ^= value + 0x9E3779B97F4A7C15ull + (topology << 6) + (topology >> 2);
    };
    mix(compiled.graph.nodes.size());
    for (const core::NodeGraphNode& node : compiled.graph.nodes) {
        mix(node.id);
        for (unsigned char ch : node.type) mix(ch);
    }
    for (const core::NodeGraphCable& cable : compiled.graph.cables) {
        mix(cable.from);
        mix(cable.to);
    }
    uint64_t planVersion = graphVersion ^ topology ^
                           static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&compiled));

    std::lock_guard<std::mutex> lock(sharedPreviewGraphicsPoolMutex());
    PreviewGraphicsPool& preview = sharedPreviewGraphicsPool();

    const ClipVectorTransform identity;
    const QImage& finalRef = renderVisual(compiled, planVersion, time, beat, width, height,
                                          preview.noiseTile, preview.pool, identity, nullptr,
                                          false, true);

    auto flatten = [](const QImage& src) {
        if (src.isNull()) return QImage();
        QImage out(src.size(), QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::black);
        QPainter painter(&out);
        painter.drawImage(0, 0, src);
        painter.end();
        return out;
    };

    nodeImages.clear();
    bool anyVisual = false;
    const size_t n = compiled.graph.nodes.size();
    for (size_t idx = 0; idx < n && idx < preview.pool.nodeOutputs.size(); ++idx) {
        const core::NodeGraphNode& node = compiled.graph.nodes[idx];
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Visual) continue;
        if (node.type == "frame") continue;
        const QImage* imagePtr = preview.pool.nodeOutputs[idx];
        if (!imagePtr || imagePtr->isNull()) continue;
        nodeImages[node.id] = flatten(*imagePtr);
        anyVisual = true;
    }
    if (!anyVisual) return false;
    output = flatten(finalRef);
    return true;
}

bool renderScene3DPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                          double time, double beat, int width, int height,
                          uint32_t preferredRenderNodeId, QImage& output,
                          Preview3DScene& scene) {
    output = QImage();
    scene = Preview3DScene{};
    if (width <= 0 || height <= 0 || compiled.graph.nodes.empty()) return false;

    uint64_t topology = 1469598103934665603ull;
    auto mix = [&](uint64_t value) {
        topology ^= value + 0x9E3779B97F4A7C15ull + (topology << 6) + (topology >> 2);
    };
    mix(compiled.graph.nodes.size());
    for (const core::NodeGraphNode& node : compiled.graph.nodes) {
        mix(node.id);
        for (unsigned char ch : node.type) mix(ch);
    }
    for (const core::NodeGraphCable& cable : compiled.graph.cables) {
        mix(cable.from);
        mix(cable.to);
    }
    const uint64_t planVersion =
        graphVersion ^ topology ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&compiled));

    std::lock_guard<std::mutex> lock(sharedPreviewGraphicsPoolMutex());
    PreviewGraphicsPool& preview = sharedPreviewGraphicsPool();
    const ClipVectorTransform identity;
    renderVisual(compiled, planVersion, time, beat, width, height, preview.noiseTile,
                 preview.pool, identity, nullptr, false, true);

    const size_t n = compiled.graph.nodes.size();
    size_t renderIdx = SIZE_MAX;
    if (preferredRenderNodeId != 0) {
        const auto it = compiled.index_by_id.find(preferredRenderNodeId);
        if (it != compiled.index_by_id.end() && it->second < n &&
            compiled.graph.nodes[it->second].type == "render3d")
            renderIdx = it->second;
    }
    if (renderIdx == SIZE_MAX) {
        for (size_t i = 0; i < n; ++i) {
            if (compiled.graph.nodes[i].type == "render3d") {
                renderIdx = i;
                break;
            }
        }
    }
    if (renderIdx == SIZE_MAX || renderIdx >= preview.pool.nodeOutputs.size()) return false;
    const QImage* image = preview.pool.nodeOutputs[renderIdx];
    if (!image || image->isNull()) return false;
    output = image->copy();
    scene.valid = true;
    scene.renderNodeId = compiled.graph.nodes[renderIdx].id;

    const auto inputsIt = compiled.inputs.find(renderIdx);
    if (inputsIt != compiled.inputs.end()) {
        const auto camIt = inputsIt->second.find("camera");
        if (camIt != inputsIt->second.end() && camIt->second < n &&
            camIt->second < preview.pool.threeD.size()) {
            const Visual3DNodeState& camState = preview.pool.threeD[camIt->second];
            if (camState.cameraValid) {
                for (int k = 0; k < 3; ++k) {
                    scene.cameraPos[k] = camState.camera.position[k];
                    scene.cameraTarget[k] = camState.camera.target[k];
                }
                scene.fovDeg = camState.camera.fovDeg;
                scene.nearZ = camState.camera.nearZ;
                scene.farZ = camState.camera.farZ;
            }
        }
    }
    return true;
}

void setNodeGraphClipTransform(void* source, float posXNorm, float posYNorm, float scaleX,
                               float scaleY, float rotationDeg, float anchorX, float anchorY) {
    if (!source) return;
    auto* obsSource = static_cast<obs_source_t*>(source);
    const char* id = obs_source_get_id(obsSource);
    if (!id || std::strcmp(id, "rona_nodes") != 0) return;
    auto* data = static_cast<NodeGraphSource*>(obs_obj_get_data(obsSource));
    if (!data) return;

    constexpr float kEps = 1e-4f;
    bool changed = false;
    auto update = [&](std::atomic<float>& slot, float value) {
        if (std::fabs(slot.load(std::memory_order_relaxed) - value) > kEps) {
            slot.store(value, std::memory_order_relaxed);
            changed = true;
        }
    };
    update(data->clipPosXNorm, posXNorm);
    update(data->clipPosYNorm, posYNorm);
    update(data->clipScaleX, scaleX);
    update(data->clipScaleY, scaleY);
    update(data->clipRotationDeg, rotationDeg);
    update(data->clipAnchorX, anchorX);
    update(data->clipAnchorY, anchorY);
    if (changed) {
        data->frameDirty.store(true);
    }
}

void setNodeGraphClipMidi(void* source, const core::MidiClipData& midiClip) {
    if (!source) return;
    auto* obsSource = static_cast<obs_source_t*>(source);
    const char* id = obs_source_get_id(obsSource);
    if (!id || std::strcmp(id, "rona_nodes") != 0) return;
    auto* data = static_cast<NodeGraphSource*>(obs_obj_get_data(obsSource));
    if (!data) return;

    std::lock_guard<std::mutex> lock(data->clipMidiMutex);
    if (data->clipMidi && *data->clipMidi == midiClip) return;
    if (data->clipMidi) {
        data->retiredMidi.emplace_back(std::move(data->clipMidi),
                                       data->audioBlockCount.load(std::memory_order_relaxed));
    }
    data->clipMidi = std::make_shared<core::MidiClipData>(midiClip);
    data->audioClipMidiRaw.store(data->clipMidi.get(), std::memory_order_release);
    const uint64_t nowBlock = data->audioBlockCount.load(std::memory_order_relaxed);
    const bool consumerActive = data->audioConsumerActive.load(std::memory_order_relaxed);
    auto& retired = data->retiredMidi;
    retired.erase(std::remove_if(retired.begin(), retired.end(),
                                 [&](const auto& entry) {
                                     return !consumerActive || nowBlock - entry.second >= 2;
                                 }),
                  retired.end());
}

void setNodeGraphAudioLevels(void* source, float gain, float pan, bool active) {
    if (!source) return;
    auto* obsSource = static_cast<obs_source_t*>(source);
    const char* id = obs_source_get_id(obsSource);
    if (!id || std::strcmp(id, "rona_nodes") != 0) return;
    auto* data = static_cast<NodeGraphSource*>(obs_obj_get_data(obsSource));
    if (!data) return;
    data->audioGain.store(std::max(0.0f, gain), std::memory_order_relaxed);
    data->audioPan.store(std::clamp(pan, -1.0f, 1.0f), std::memory_order_relaxed);
    data->audioMixActive.store(active, std::memory_order_relaxed);
}

} // namespace rona::render
#else
namespace rona::render {
void registerNodeGraphSource() {}
struct NodeGraphFrameRenderer::Impl {};
NodeGraphFrameRenderer::NodeGraphFrameRenderer() : impl_(std::make_unique<Impl>()) {}
NodeGraphFrameRenderer::~NodeGraphFrameRenderer() = default;
bool NodeGraphFrameRenderer::render(const core::CompiledGraph&, uint64_t, double, double, int,
                                    int, QImage&) {
    return false;
}
bool renderNodeGraphPreview(const core::CompiledGraph&, uint64_t, double, double, int, int,
                            QImage&, std::unordered_map<uint32_t, QImage>&) {
    return false;
}
bool renderScene3DPreview(const core::CompiledGraph&, uint64_t, double, double, int, int,
                          uint32_t, QImage&, Preview3DScene&) {
    return false;
}
void setNodeGraphClipTransform(void*, float, float, float, float, float, float, float) {}
void setNodeGraphClipMidi(void*, const core::MidiClipData&) {}
void setNodeGraphAudioLevels(void*, float, float, bool) {}
void releaseNodeGraphPreviewFeeds() {}
} // namespace rona::render
#endif

