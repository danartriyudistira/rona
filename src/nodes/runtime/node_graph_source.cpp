#include "nodes/runtime/node_graph_source.h"
#include "nodes/runtime/node_graph_preview.h"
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
#include <QPainter>
#include <QPainterPath>
#include <QTransform>
#include <QSvgRenderer>

#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"
#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/midi/midi_fx.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "rona/platform/midi_input.h"
#include "rona/platform/midi_output.h"
#include "nodes/modules/visual/source/particle_morph.h"
#include "nodes/modules/visual/source/hypercube.h"
#include "nodes/modules/visual/source/typography.h"

namespace rona::render {
namespace {

using core::CompiledGraph;
using core::NodeGraph;
using core::NodeTypeSpec;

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

QImage cachedSvg(const QString& document, int width, int height, const QString& fit) {
    static std::mutex cacheMutex;
    static std::unordered_map<std::string, QImage> cache;
    if (document.isEmpty() || width <= 0 || height <= 0) return QImage();
    const std::string key = document.toStdString() + "|" + std::to_string(width) + "x" +
                            std::to_string(height) + "|" + fit.toStdString();
    std::lock_guard<std::mutex> lock(cacheMutex);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    QSvgRenderer renderer(document.toUtf8());
    if (!renderer.isValid()) return QImage();
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    const QRectF canvas(0.0, 0.0, width, height);
    QRectF target = canvas;
    if (fit != QStringLiteral("stretch")) {
        const QRectF viewBox = renderer.viewBoxF();
        const double sourceAspect = viewBox.height() > 0.0
                                        ? viewBox.width() / viewBox.height()
                                        : static_cast<double>(width) / height;
        const double canvasAspect = static_cast<double>(width) / height;
        const bool cover = fit == QStringLiteral("cover");
        double targetWidth = width;
        double targetHeight = height;
        if ((sourceAspect > canvasAspect) == cover) {
            targetHeight = height;
            targetWidth = height * sourceAspect;
        } else {
            targetWidth = width;
            targetHeight = width / sourceAspect;
        }
        target = QRectF((width - targetWidth) * 0.5, (height - targetHeight) * 0.5,
                        targetWidth, targetHeight);
    }
    renderer.render(&painter, target);
    if (cache.size() > 8) cache.clear();
    cache.emplace(key, image);
    return image;
}

QImage cachedSvgFile(const QString& path, int width, int height, const QString& fit) {
    struct FileCache {
        qint64 size = -1;
        qint64 modified = -1;
        QString document;
    };
    static std::mutex fileMutex;
    static std::unordered_map<std::string, FileCache> files;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) return QImage();
    const std::string key = path.toStdString();
    QString document;
    {
        std::lock_guard<std::mutex> lock(fileMutex);
        FileCache& cached = files[key];
        const qint64 size = info.size();
        const qint64 modified = info.lastModified().toMSecsSinceEpoch();
        if (cached.size != size || cached.modified != modified || cached.document.isEmpty()) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QImage();
            cached.document = QString::fromUtf8(file.readAll());
            cached.size = size;
            cached.modified = modified;
        }
        document = cached.document;
    }
    return cachedSvg(document, width, height, fit);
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

    QFont label(QStringLiteral("Segoe UI"));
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

/// Lock-free real-time telemetry published at ~47 Hz by the 48 kHz audio synthesis thread
/// and consumed at 0 cost by `renderVisual()` on the OBS video thread.
struct LiveAudioTelemetry {
    static constexpr size_t kMaxNodes = 256;
    static constexpr size_t kWaveSamples = 64;

    std::atomic<uint64_t> version{0};
    std::atomic<float> masterRms{0.0f};
    std::atomic<float> masterPeak{0.0f};
    std::array<std::atomic<float>, kMaxNodes> nodeMod{};
    std::array<std::atomic<float>, kWaveSamples> waveLeft{};
    std::array<std::atomic<float>, kWaveSamples> waveRight{};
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

// --- particle / 3D point-cloud pipeline -----------------------------------
// Nodes `points_generator -> particle_simulate -> orbit_camera -> particle_render` carry
// `ParticleState` internally through Texture ports (compile-time type safety only). The
// simulation is analytic/deterministic in `time`, so scrubbing, pause and previews match
// the final video without per-frame mutable history.

struct ParticlePoint {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float age = 0.5f;
    float life = 1.0f;
    float seed = 0.0f;
    float size = 1.0f;
};

struct OrbitCameraState {
    bool valid = false;
    float yaw = 28.0f;
    float pitch = 18.0f;
    float roll = 0.0f;
    float distance = 4.2f;
    float fov = 55.0f;
    float zoom = 1.0f;
    float targetX = 0.0f, targetY = 0.0f, targetZ = 0.0f;
};

struct ParticleState {
    bool valid = false;
    bool hasCamera = false;
    std::vector<ParticlePoint> points;
    OrbitCameraState camera;
};

inline uint32_t particleHash(uint32_t index, uint32_t seed, uint32_t channel) {
    uint32_t x = index * 0x9E3779B1u ^ (seed + 0x7F4A7C15u) ^ (channel * 0x85EBCA6Bu);
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

inline float particleRand(uint32_t index, uint32_t seed, uint32_t channel) {
    return static_cast<float>(particleHash(index, seed, channel) & 0xFFFFFFu) /
           16777215.0f;
}

QColor mixParticleColor(const QColor& a, const QColor& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return QColor(static_cast<int>(std::lround(a.red() + (b.red() - a.red()) * t)),
                  static_cast<int>(std::lround(a.green() + (b.green() - a.green()) * t)),
                  static_cast<int>(std::lround(a.blue() + (b.blue() - a.blue()) * t)));
}

void generateParticleState(ParticleState& out, const QString& shape, int count, float radius,
                           float spread, float size, float seedValue,
                           const QImage* texture) {
    out.valid = true;
    out.hasCamera = false;
    out.points.clear();
    count = std::clamp(count, 16, 6000);
    radius = std::clamp(radius, 0.05f, 8.0f);
    spread = std::clamp(spread, 0.0f, 4.0f);
    size = std::clamp(size, 0.05f, 8.0f);
    const uint32_t seed = static_cast<uint32_t>(std::lround(std::max(0.0f, seedValue)));
    out.points.reserve(static_cast<size_t>(count));

    QString dist = shape;
    if (texture && !texture->isNull() && dist == QStringLiteral("texture")) {
        const int tw = texture->width();
        const int th = texture->height();
        const float aspect = static_cast<float>(tw) / static_cast<float>(std::max(1, th));
        const int maxAttempts = count * 8;
        for (int attempt = 0; attempt < maxAttempts &&
                                static_cast<int>(out.points.size()) < count;
             ++attempt) {
            const uint32_t idx = static_cast<uint32_t>(attempt);
            const float u = particleRand(idx, seed, 11u);
            const float v = particleRand(idx, seed, 12u);
            const int sx = std::clamp(static_cast<int>(u * tw), 0, tw - 1);
            const int sy = std::clamp(static_cast<int>(v * th), 0, th - 1);
            const QColor c = texture->pixelColor(sx, sy);
            const float luma = (0.2126f * c.redF() + 0.7152f * c.greenF() +
                                0.0722f * c.blueF()) *
                               c.alphaF();
            if (c.alpha() < 20 || luma < 0.05f) continue;
            ParticlePoint p;
            p.x = (u - 0.5f) * 2.0f * radius * std::max(1.0f, aspect);
            p.y = (0.5f - v) * 2.0f * radius;
            p.z = (particleRand(idx, seed, 13u) - 0.5f) * spread * radius;
            p.vx = (u - 0.5f) * 0.5f;
            p.vy = (0.5f - v) * 0.5f;
            p.vz = (particleRand(idx, seed, 14u) - 0.5f) * 0.5f;
            p.seed = particleRand(idx, seed, 15u);
            p.size = size;
            p.age = 0.5f;
            p.life = 1.0f;
            out.points.push_back(p);
        }
        // Ensure the requested count is always met even for very dark textures.
        while (static_cast<int>(out.points.size()) < count) {
            const uint32_t idx = static_cast<uint32_t>(out.points.size());
            ParticlePoint p;
            const float u = particleRand(idx, seed, 21u);
            const float v = particleRand(idx, seed, 22u);
            p.x = (u - 0.5f) * 2.0f * radius * std::max(1.0f, aspect);
            p.y = (0.5f - v) * 2.0f * radius;
            p.z = (particleRand(idx, seed, 23u) - 0.5f) * spread * radius;
            p.vx = (u - 0.5f) * 0.5f;
            p.vy = (0.5f - v) * 0.5f;
            p.vz = (particleRand(idx, seed, 24u) - 0.5f) * 0.5f;
            p.seed = particleRand(idx, seed, 25u);
            p.size = size;
            p.age = 0.5f;
            p.life = 1.0f;
            out.points.push_back(p);
        }
        return;
    }
    if (dist == QStringLiteral("texture")) dist = QStringLiteral("sphere");

    const float goldenAngle = 2.399963229728653f;
    for (int i = 0; i < count; ++i) {
        const uint32_t idx = static_cast<uint32_t>(i);
        ParticlePoint p;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        const float r1 = particleRand(idx, seed, 1u);
        const float r2 = particleRand(idx, seed, 2u);
        const float r3 = particleRand(idx, seed, 3u);
        const float jitter = spread * 0.22f;
        if (dist == QStringLiteral("sphere_volume")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            y = 1.0f - 2.0f * t;
            const float ring = std::sqrt(std::max(0.0f, 1.0f - y * y));
            const float theta = goldenAngle * static_cast<float>(i) + seedValue;
            const float rr = std::cbrt(std::max(0.0f, r1)) * radius;
            x = std::cos(theta) * ring * rr;
            z = std::sin(theta) * ring * rr;
            y = y * rr;
        } else if (dist == QStringLiteral("box")) {
            x = (r1 * 2.0f - 1.0f) * radius;
            y = (r2 * 2.0f - 1.0f) * radius;
            z = (r3 * 2.0f - 1.0f) * radius;
        } else if (dist == QStringLiteral("disk")) {
            const float theta = r1 * 6.28318530718f;
            const float rr = std::sqrt(r2) * radius;
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (r3 - 0.5f) * spread * 0.12f * radius;
        } else if (dist == QStringLiteral("ring")) {
            const float theta = static_cast<float>(i) / static_cast<float>(count) *
                                    6.28318530718f +
                                (r1 - 0.5f) * spread * 0.2f;
            const float rr = radius * (1.0f + (r2 - 0.5f) * spread * 0.25f);
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (r3 - 0.5f) * spread * 0.2f * radius;
        } else if (dist == QStringLiteral("spiral")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float theta = t * 14.0f * 3.14159265359f + seedValue;
            const float rr = radius * (0.08f + 0.92f * t);
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (t - 0.5f) * radius * 0.9f;
        } else if (dist == QStringLiteral("helix")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float theta = t * 6.0f * 6.28318530718f + seedValue;
            x = std::cos(theta) * radius;
            z = std::sin(theta) * radius;
            y = (t - 0.5f) * radius * 2.4f;
        } else if (dist == QStringLiteral("grid")) {
            const int n = std::max(2, static_cast<int>(std::ceil(std::cbrt(
                                          static_cast<double>(count)))));
            const int ix = i % n;
            const int iy = (i / n) % n;
            const int iz = (i / (n * n)) % n;
            const float inv = 1.0f / static_cast<float>(std::max(1, n - 1));
            x = (static_cast<float>(ix) * inv - 0.5f) * 2.0f * radius;
            y = (static_cast<float>(iy) * inv - 0.5f) * 2.0f * radius;
            z = (static_cast<float>(iz) * inv - 0.5f) * 2.0f * radius;
        } else {
            // Fibonacci sphere surface (default, compact & evenly distributed).
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float sy = 1.0f - 2.0f * t;
            const float ring = std::sqrt(std::max(0.0f, 1.0f - sy * sy));
            const float theta = goldenAngle * static_cast<float>(i) + seedValue;
            x = std::cos(theta) * ring * radius;
            y = sy * radius;
            z = std::sin(theta) * ring * radius;
        }
        x += (r1 - 0.5f) * jitter;
        y += (r2 - 0.5f) * jitter;
        z += (r3 - 0.5f) * jitter;
        p.x = x;
        p.y = y;
        p.z = z;
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len > 1e-4f) {
            p.vx = x / len;
            p.vy = y / len;
            p.vz = z / len;
        } else {
            p.vx = r1 - 0.5f;
            p.vy = r2 - 0.5f;
            p.vz = r3 - 0.5f;
        }
        p.seed = particleRand(idx, seed, 5u);
        p.size = size;
        p.age = 0.5f;
        p.life = 1.0f;
        out.points.push_back(p);
    }
}

void simulateParticleState(ParticleState& out, const ParticleState* in, double time,
                           float lifetime, float speed, float spread, float gravity,
                           float turbulence, float turbScale, float air, float swirl,
                           float timeScale, float seedValue, float sizeScale) {
    out = ParticleState{};
    out.valid = true;
    if (in && in->valid) {
        out.hasCamera = in->hasCamera;
        out.camera = in->camera;
    }
    if (!in || !in->valid || in->points.empty()) return;
    lifetime = std::max(0.05f, lifetime);
    turbScale = std::max(0.01f, turbScale);
    const uint32_t seed = static_cast<uint32_t>(std::lround(std::max(0.0f, seedValue)));
    const float t = static_cast<float>(time * static_cast<double>(timeScale));
    out.points.resize(in->points.size());
    for (size_t i = 0; i < in->points.size(); ++i) {
        const ParticlePoint& src = in->points[i];
        const uint32_t idx = static_cast<uint32_t>(i);
        const float phase = particleRand(idx, seed, 31u) * lifetime;
        float age = std::fmod(t + phase, lifetime);
        if (age < 0.0f) age += lifetime;
        const float ageN = age / lifetime;

        const float rx = particleRand(idx, seed, 32u) * 2.0f - 1.0f;
        const float ry = particleRand(idx, seed, 33u) * 2.0f - 1.0f;
        const float rz = particleRand(idx, seed, 34u) * 2.0f - 1.0f;
        const float amp = speed * (0.45f + particleRand(idx, seed, 35u) * 0.85f);
        float vx = src.vx * amp + rx * spread * speed;
        float vy = src.vy * amp + ry * spread * speed;
        float vz = src.vz * amp + rz * spread * speed;

        const float damp = air > 0.001f ? (1.0f - std::exp(-air * age)) / air : age;
        float px = src.x + vx * damp;
        float py = src.y + vy * damp;
        float pz = src.z + vz * damp;
        py -= 0.5f * gravity * age * age;

        if (turbulence > 0.0001f) {
            const float f = turbScale * 2.2f;
            const float ox = particleRand(idx, seed, 36u) * 6.2831853f;
            const float oy = particleRand(idx, seed, 37u) * 6.2831853f;
            const float oz = particleRand(idx, seed, 38u) * 6.2831853f;
            const float ph = age * f;
            const float tx = std::sin(ph + ox) + 0.55f * std::sin(ph * 2.17f + oy);
            const float ty = std::sin(ph * 1.13f + oy) + 0.55f * std::cos(ph * 2.41f + oz);
            const float tz = std::sin(ph * 0.87f + oz) + 0.55f * std::cos(ph * 1.93f + ox);
            const float amount = turbulence * age * 0.34f;
            px += tx * amount;
            py += ty * amount;
            pz += tz * amount;
        }
        if (swirl > 0.0001f) {
            const float angle = swirl * age * 1.15f;
            const float cs = std::cos(angle), sn = std::sin(angle);
            const float dx = px - src.x;
            const float dz = pz - src.z;
            px = src.x + dx * cs - dz * sn;
            pz = src.z + dx * sn + dz * cs;
        }
        ParticlePoint& dst = out.points[i];
        dst.x = px;
        dst.y = py;
        dst.z = pz;
        dst.vx = vx;
        dst.vy = vy;
        dst.vz = vz;
        dst.age = age;
        dst.life = lifetime;
        dst.seed = src.seed;
        dst.size = src.size * sizeScale;
        (void)ageN;
    }
}

ParticleState applyOrbitCameraState(const ParticleState* in, double time, float yaw, float pitch,
                                    float roll, float distance, float fov, float zoom,
                                    float autoOrbit, float targetX, float targetY, float targetZ) {
    ParticleState out;
    if (in && in->valid) {
        out = *in;
    }
    out.valid = true;
    out.hasCamera = true;
    OrbitCameraState& cam = out.camera;
    cam.valid = true;
    cam.yaw = yaw + autoOrbit * static_cast<float>(time);
    cam.pitch = std::clamp(pitch, -85.0f, 85.0f);
    cam.roll = roll;
    cam.distance = std::clamp(distance, 0.2f, 40.0f);
    cam.fov = std::clamp(fov, 10.0f, 150.0f);
    cam.zoom = std::clamp(zoom, 0.05f, 8.0f);
    cam.targetX = targetX;
    cam.targetY = targetY;
    cam.targetZ = targetZ;
    return out;
}

struct ParticleRenderParams {
    int width = 1280;
    int height = 720;
    float size = 4.2f;
    float opacity = 1.0f;
    float glow = 0.65f;
    float depthFade = 0.65f;
    float sizeOverLife = -0.45f;
    float lifetimeFade = 0.7f;
    float frames = 1.0f;
    bool additive = true;
    bool depthSort = true;
    bool useSprite = true;
    QColor colorA = QColor("#FFF4D6");
    QColor colorB = QColor("#FFB020");
    QColor colorC = QColor("#FF2D55");
    QColor background = QColor("#05070B");
    float backgroundAlpha = 1.0f;
};

void renderParticleImage(QImage& output, const ParticleState& state, OrbitCameraState cam,
                         const QImage* sprite, const QImage* gradient,
                         const ParticleRenderParams& p, double time) {
    const int width = p.width;
    const int height = p.height;
    if (width <= 0 || height <= 0) return;
    if (output.isNull() || output.width() != width || output.height() != height ||
        output.format() != QImage::Format_ARGB32_Premultiplied) {
        output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    QColor bg = p.background;
    bg.setAlphaF(std::clamp(p.backgroundAlpha, 0.0f, 1.0f));
    output.fill(bg);
    if (!state.valid || state.points.empty()) return;

    // 64-entry lifetime colour ramp. A wired Gradient texture acts as the ramp source.
    std::array<QRgb, 64> ramp{};
    if (gradient && !gradient->isNull() && gradient->width() > 0 && gradient->height() > 0) {
        const int gy = gradient->height() / 2;
        for (int i = 0; i < 64; ++i) {
            const int gx = std::clamp(static_cast<int>(std::lround(
                                          static_cast<double>(i) / 63.0 * (gradient->width() - 1))),
                                      0, gradient->width() - 1);
            ramp[static_cast<size_t>(i)] = gradient->pixelColor(gx, gy).rgb();
        }
    } else {
        for (int i = 0; i < 64; ++i) {
            const float t = static_cast<float>(i) / 63.0f;
            const QColor c = t < 0.5f ? mixParticleColor(p.colorA, p.colorB, t * 2.0f)
                                      : mixParticleColor(p.colorB, p.colorC, (t - 0.5f) * 2.0f);
            ramp[static_cast<size_t>(i)] = c.rgb();
        }
    }

    const float minDim = static_cast<float>(std::min(width, height));
    const float cx = width * 0.5f;
    const float cy = height * 0.5f;
    const float yaw = cam.yaw * 0.01745329252f;
    const float pitch = std::clamp(cam.pitch, -85.0f, 85.0f) * 0.01745329252f;
    const float roll = cam.roll * 0.01745329252f;
    const float cyw = std::cos(yaw), syw = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float dist = std::clamp(cam.distance, 0.2f, 40.0f);
    const float fovRad = std::clamp(cam.fov, 10.0f, 150.0f) * 0.01745329252f;
    const float focal = (0.5f * minDim / std::tan(fovRad * 0.5f)) * cam.zoom;
    const float sizeScale = minDim / 720.0f;
    const float globalOpacity = std::clamp(p.opacity, 0.0f, 1.0f);
    const float glow = std::clamp(p.glow, 0.0f, 1.0f);
    const float sizeOverLife = std::clamp(p.sizeOverLife, -1.0f, 1.0f);
    const float lifetimeFade = std::clamp(p.lifetimeFade, 0.0f, 1.0f);
    const float depthFade = std::clamp(p.depthFade, 0.0f, 1.0f);
    const float framesF = std::clamp(p.frames, 1.0f, 16.0f);
    const int frameCount = std::clamp(static_cast<int>(std::lround(framesF)), 1, 16);

    struct ProjectedPoint {
        float x = 0.0f, y = 0.0f, z = 0.0f, r = 1.0f, age = 0.5f;
        QRgb rgb = 0;
    };
    std::vector<ProjectedPoint> projected;
    projected.reserve(state.points.size());
    for (const ParticlePoint& pt : state.points) {
        float x = pt.x - cam.targetX;
        float y = pt.y - cam.targetY;
        float z = pt.z - cam.targetZ;
        const float x1 = x * cyw - z * syw;
        const float z1 = x * syw + z * cyw;
        const float y2 = y * cp - z1 * sp;
        const float z2 = y * sp + z1 * cp;
        const float x3 = x1 * cr - y2 * sr;
        const float y3 = x1 * sr + y2 * cr;
        const float zc = z2 + dist;
        if (zc < 0.12f) continue;
        const float scale = focal / zc;
        const float ageN = pt.life > 1e-5f ? std::clamp(pt.age / pt.life, 0.0f, 1.0f) : 0.5f;
        float sizeFactor = 1.0f + sizeOverLife * (ageN - 0.15f);
        sizeFactor = std::clamp(sizeFactor, 0.1f, 2.5f);
        const float rr = std::max(0.45f, p.size * pt.size * cam.zoom *
                                            (dist / std::max(0.5f, zc)) * sizeScale *
                                            sizeFactor);
        ProjectedPoint pp;
        pp.x = cx + x3 * scale;
        pp.y = cy - y3 * scale;
        pp.z = zc;
        pp.r = rr;
        pp.age = ageN;
        pp.rgb = ramp[static_cast<size_t>(std::clamp(static_cast<int>(ageN * 63.0f), 0, 63))];
        const float margin = rr * 2.8f + 2.0f;
        if (pp.x < -margin || pp.x > width + margin || pp.y < -margin ||
            pp.y > height + margin)
            continue;
        projected.push_back(pp);
    }
    if (projected.empty()) return;
    if (p.depthSort || !p.additive) {
        std::stable_sort(projected.begin(), projected.end(),
                         [](const ProjectedPoint& a, const ProjectedPoint& b) {
                             return a.z > b.z;
                         });
    }

    const QImage* spriteImg = (p.useSprite && sprite && !sprite->isNull() &&
                               sprite->width() > 0 && sprite->height() > 0)
                                  ? sprite
                                  : nullptr;

    // Radial falloff lookup: intensity depends only on (distance / outer)^2, so the sqrt
    // and exp are evaluated 256 times per frame instead of once per covered pixel.
    constexpr int kFalloffSize = 256;
    std::array<float, kFalloffSize> falloff{};
    const float glowExtent = 1.0f + glow * 2.0f;
    for (int i = 0; i < kFalloffSize; ++i) {
        const float t2 = static_cast<float>(i) / static_cast<float>(kFalloffSize - 1);
        const float distNorm = std::sqrt(t2);
        const float core = std::max(0.0f, 1.0f - distNorm * glowExtent);
        float intensity = core * core + core * core * core * 0.55f;
        if (glow > 0.0001f) intensity += glow * 0.72f * std::exp(-t2 / 0.3528f);
        falloff[static_cast<size_t>(i)] = intensity;
    }
    const int spriteFrameW =
        spriteImg ? std::max(1, spriteImg->width() / frameCount) : 0;

    auto blendPixel = [&](QRgb& dst, float r, float g, float b, float a) {
        if (a <= 0.0001f) return;
        a = std::min(a, 1.0f);
        const int sr8 = static_cast<int>(std::clamp(r * a, 0.0f, 255.0f));
        const int sg8 = static_cast<int>(std::clamp(g * a, 0.0f, 255.0f));
        const int sb8 = static_cast<int>(std::clamp(b * a, 0.0f, 255.0f));
        int dr = qRed(dst), dg = qGreen(dst), db = qBlue(dst), da = qAlpha(dst);
        if (p.additive) {
            const int nr = std::min(255, dr + sr8);
            const int ng = std::min(255, dg + sg8);
            const int nb = std::min(255, db + sb8);
            int na = da;
            if (da < 255) {
                na = std::max(na, std::max(nr, std::max(ng, nb)));
                na = std::min(255, std::max(na, static_cast<int>(a * 255.0f)));
            }
            dst = qRgba(nr, ng, nb, na);
        } else {
            const float inv = 1.0f - a;
            const int nr = std::min(255, sr8 + static_cast<int>(dr * inv));
            const int ng = std::min(255, sg8 + static_cast<int>(dg * inv));
            const int nb = std::min(255, sb8 + static_cast<int>(db * inv));
            int na = std::min(255, static_cast<int>(a * 255.0f + da * inv));
            if (na < 255) {
                dst = qRgba(std::min(nr, na), std::min(ng, na), std::min(nb, na), na);
            } else {
                dst = qRgba(nr, ng, nb, 255);
            }
        }
    };

    for (const ProjectedPoint& pp : projected) {
        const float ageN = pp.age;
        float fade = 1.0f;
        if (lifetimeFade > 0.0001f) {
            const float fadeIn = std::clamp(ageN / 0.08f, 0.0f, 1.0f);
            const float fadeOut = std::clamp((1.0f - ageN) / 0.35f, 0.0f, 1.0f);
            fade = 1.0f - lifetimeFade * (1.0f - std::min(fadeIn, fadeOut));
        }
        const float depthFactor =
            1.0f - depthFade * 0.45f * std::max(0.0f, pp.z / std::max(0.3f, dist) - 0.65f);
        const float alpha = globalOpacity * fade * std::clamp(depthFactor, 0.2f, 1.0f);
        if (alpha <= 0.001f) continue;
        const int cr8 = qRed(pp.rgb), cg8 = qGreen(pp.rgb), cb8 = qBlue(pp.rgb);

        if (spriteImg) {
            const float half = std::max(1.0f, pp.r * 2.6f);
            const int x0 = std::max(0, static_cast<int>(std::floor(pp.x - half)));
            const int x1 = std::min(width - 1, static_cast<int>(std::ceil(pp.x + half)));
            const int y0 = std::max(0, static_cast<int>(std::floor(pp.y - half)));
            const int y1 = std::min(height - 1, static_cast<int>(std::ceil(pp.y + half)));
            const int frame = std::clamp(static_cast<int>(ageN * frameCount), 0,
                                         frameCount - 1);
            const int sxBase = frame * spriteFrameW;
            const float invSpan = 0.5f / half;
            for (int y = y0; y <= y1; ++y) {
                QRgb* row = reinterpret_cast<QRgb*>(output.scanLine(y));
                const float v = (static_cast<float>(y) + 0.5f - pp.y) * invSpan + 0.5f;
                if (v < 0.0f || v > 1.0f) continue;
                const int sy = std::clamp(static_cast<int>(v * (spriteImg->height() - 1)),
                                          0, spriteImg->height() - 1);
                const QRgb* srow = spriteImg->format() == QImage::Format_ARGB32_Premultiplied
                                       ? reinterpret_cast<const QRgb*>(
                                             spriteImg->constScanLine(sy))
                                       : nullptr;
                for (int x = x0; x <= x1; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f - pp.x) * invSpan + 0.5f;
                    if (u < 0.0f || u > 1.0f) continue;
                    const int sx = sxBase + std::clamp(static_cast<int>(u * (spriteFrameW - 1)),
                                                       0, spriteFrameW - 1);
                    QRgb sp = srow ? srow[sx] : spriteImg->pixel(sx, sy);
                    const int sa = qAlpha(sp);
                    if (sa <= 0) continue;
                    const QRgb un = srow ? qUnpremultiply(sp) : sp;
                    const float sr = static_cast<float>(qRed(un)) / 255.0f;
                    const float sg = static_cast<float>(qGreen(un)) / 255.0f;
                    const float sb = static_cast<float>(qBlue(un)) / 255.0f;
                    blendPixel(row[x], cr8 * sr, cg8 * sg, cb8 * sb,
                               alpha * static_cast<float>(sa) / 255.0f);
                }
            }
            continue;
        }

        const float outer = std::max(0.8f, pp.r * glowExtent);
        const float invOuter2 = 1.0f / (outer * outer);
        const bool fastAdd = p.additive && p.backgroundAlpha > 0.999f;
        const float alpha255 = alpha * 255.0f;
        const int x0 = std::max(0, static_cast<int>(std::floor(pp.x - outer)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(pp.x + outer)));
        const int y0 = std::max(0, static_cast<int>(std::floor(pp.y - outer)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(pp.y + outer)));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(output.scanLine(y));
            const float dy = static_cast<float>(y) + 0.5f - pp.y;
            const float dy2 = dy * dy;
            if (fastAdd) {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = static_cast<float>(x) + 0.5f - pp.x;
                    const float t2 = (dx * dx + dy2) * invOuter2;
                    if (t2 >= 1.0f) continue;
                    const float intensity =
                        falloff[static_cast<size_t>(static_cast<int>(t2 * (kFalloffSize - 1)))];
                    int sa = static_cast<int>(alpha255 * intensity);
                    if (sa <= 0) continue;
                    if (sa > 255) sa = 255;
                    const uint32_t px = row[x];
                    int nr = static_cast<int>((px >> 16) & 0xFFu) + ((cr8 * sa) >> 8);
                    int ng = static_cast<int>((px >> 8) & 0xFFu) + ((cg8 * sa) >> 8);
                    int nb = static_cast<int>(px & 0xFFu) + ((cb8 * sa) >> 8);
                    if (nr > 255) nr = 255;
                    if (ng > 255) ng = 255;
                    if (nb > 255) nb = 255;
                    row[x] = static_cast<QRgb>(0xFF000000u | (static_cast<uint32_t>(nr) << 16) |
                                               (static_cast<uint32_t>(ng) << 8) |
                                               static_cast<uint32_t>(nb));
                }
            } else {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = static_cast<float>(x) + 0.5f - pp.x;
                    const float t2 = (dx * dx + dy2) * invOuter2;
                    if (t2 >= 1.0f) continue;
                    const float intensity =
                        falloff[static_cast<size_t>(static_cast<int>(t2 * (kFalloffSize - 1)))];
                    if (intensity <= 0.002f) continue;
                    blendPixel(row[x], cr8, cg8, cb8, alpha * intensity);
                }
            }
        }
    }
    (void)time;
}

/// Persistent frame-buffer and plan pool owned by the OBS video thread on `NodeGraphSource`.
/// Keeps `QImage` reference counts strictly at 1 via raw `const QImage*` output pointers,
/// eliminating ~1.3–2.0 GB/s of full-HD `QImage` allocation/page-fault churn at 60 FPS.
struct VisualRenderPool {
    uint64_t planVersion = 0;
    int poolWidth = 0;
    int poolHeight = 0;

    QImage emptyImage;
    std::vector<const NodeTypeSpec*> nodeSpecs;
    std::vector<uint8_t> skipVisualNode;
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
    uint8_t pureVectorFinal = 0;
};

void prepareVisualPlan(const CompiledGraph& compiled, uint64_t graphVersion, int width,
                       int height, VisualRenderPool& pool, bool previewAll = false) {
    const NodeGraph& graph = compiled.graph;
    const size_t n = graph.nodes.size();

    if (pool.poolWidth != width || pool.poolHeight != height) {
        pool.poolWidth = width;
        pool.poolHeight = height;
        pool.emptyImage = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        pool.emptyImage.fill(Qt::transparent);
        pool.slotImages.clear();
        pool.externalImages.clear();
    }
    if (pool.slotImages.size() != n) pool.slotImages.resize(n);
    if (pool.externalImages.size() != n) pool.externalImages.resize(n);
    if (pool.subGrids.size() != n) pool.subGrids.resize(n);
    pool.nodeOutputs.assign(n, nullptr);
    pool.floatOutputs.assign(n, 0.0f);
    pool.hasFloatOutput.assign(n, 0);
    if (pool.particleStates.size() != n) pool.particleStates.resize(n);
    for (ParticleState& st : pool.particleStates) {
        st.valid = false;
        st.hasCamera = false;
        st.points.clear();
        st.camera = OrbitCameraState{};
    }

    if (pool.planVersion == graphVersion && pool.nodeSpecs.size() == n) {
        return;
    }
    pool.planVersion = graphVersion;
    pool.nodeSpecs.assign(n, nullptr);
    pool.skipVisualNode.assign(n, 0);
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
    const bool useLiveAudio =
        telemetryActive && telemetry != nullptr &&
        telemetry->version.load(std::memory_order_relaxed) == graphVersion;

    const QImage* resultPtr = nullptr;
    const QImage* lastVisualPtr = nullptr;
    bool foundOutput = false;

    for (size_t index : compiled.order) {
        if (index >= numNodes) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        if (node.type == "frame") continue;
        if (core::compiledNodeBypassed(compiled, index)) {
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
        const NodeTypeSpec* spec = pool.nodeSpecs[index];
        if (!spec) continue;
        const core::json& params = node.params;

        if (spec->domain == core::NodeDomain::Audio) {
            // Timer and Math/Vector are evaluated in the visual clock too, and before the
            // live-audio fast path so they stay reliable in visual-only graphs.
            if (node.type == "timer") {
                const QString mode = paramString(params, "mode", "seconds");
                const double speed = static_cast<double>(paramFloat(params, "speed", 1.0f));
                const double offset = static_cast<double>(paramFloat(params, "offset", 0.0f));
                double value = 0.0;
                if (mode == QStringLiteral("beats")) {
                    value = beat * speed + offset;
                } else if (mode == QStringLiteral("pingpong")) {
                    const double length =
                        std::max(0.05, static_cast<double>(paramFloat(params, "length", 4.0f)));
                    double phase = std::fmod(time * speed + offset, length * 2.0);
                    if (phase < 0.0) phase += length * 2.0;
                    value = phase <= length ? phase : (length * 2.0 - phase);
                } else {
                    value = time * speed + offset;
                }
                pool.floatOutputs[index] = static_cast<float>(value);
                pool.hasFloatOutput[index] = 1;
                continue;
            }
            if (node.type == "math_op") {
                float a = paramFloat(params, "a", 0.0f);
                float b = paramFloat(params, "b", 1.0f);
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto aIt = nodeIt->second.find("a");
                    if (aIt != nodeIt->second.end() && aIt->second < numNodes &&
                        pool.hasFloatOutput[aIt->second])
                        a = pool.floatOutputs[aIt->second];
                    const auto bIt = nodeIt->second.find("b");
                    if (bIt != nodeIt->second.end() && bIt->second < numNodes &&
                        pool.hasFloatOutput[bIt->second])
                        b = pool.floatOutputs[bIt->second];
                }
                const QString op = paramString(params, "op", "add");
                float r = 0.0f;
                if (op == QStringLiteral("subtract")) r = a - b;
                else if (op == QStringLiteral("multiply")) r = a * b;
                else if (op == QStringLiteral("divide")) r = std::fabs(b) > 1e-6f ? a / b : 0.0f;
                else if (op == QStringLiteral("pow")) r = std::pow(std::max(0.0f, a), b);
                else if (op == QStringLiteral("min")) r = std::min(a, b);
                else if (op == QStringLiteral("max")) r = std::max(a, b);
                else if (op == QStringLiteral("sin")) r = std::sin(a);
                else if (op == QStringLiteral("cos")) r = std::cos(a);
                else if (op == QStringLiteral("abs")) r = std::fabs(a);
                else if (op == QStringLiteral("fract")) r = a - std::floor(a);
                else if (op == QStringLiteral("floor")) r = std::floor(a);
                else if (op == QStringLiteral("sqrt")) r = std::sqrt(std::max(0.0f, a));
                else if (op == QStringLiteral("negate")) r = -a;
                else if (op == QStringLiteral("lerp")) {
                    const float t = std::clamp(paramFloat(params, "scale", 1.0f), 0.0f, 1.0f);
                    r = a + (b - a) * t;
                    pool.floatOutputs[index] = r + paramFloat(params, "bias", 0.0f);
                    pool.hasFloatOutput[index] = 1;
                    continue;
                } else if (op == QStringLiteral("clamp")) {
                    const float bound = std::fabs(b);
                    r = std::clamp(a, -bound, bound);
                } else {
                    r = a + b;
                }
                pool.floatOutputs[index] =
                    r * paramFloat(params, "scale", 1.0f) + paramFloat(params, "bias", 0.0f);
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
        if (pool.skipVisualNode[index]) continue;

        auto inputImagePtr = [&](const char* port) -> const QImage* {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return &pool.emptyImage;
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end() || cableIt->second >= numNodes)
                return &pool.emptyImage;
            const QImage* ptr = pool.nodeOutputs[cableIt->second];
            return (ptr && !ptr->isNull()) ? ptr : &pool.emptyImage;
        };

        auto inputWiredImagePtr = [&](const char* port) -> const QImage* {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return nullptr;
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end() || cableIt->second >= numNodes)
                return nullptr;
            const QImage* ptr = pool.nodeOutputs[cableIt->second];
            return (ptr && !ptr->isNull() && ptr != &pool.emptyImage) ? ptr : nullptr;
        };

        auto inputParticlePtr = [&](const char* port) -> const ParticleState* {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return nullptr;
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end() || cableIt->second >= numNodes)
                return nullptr;
            const ParticleState& st = pool.particleStates[cableIt->second];
            return st.valid ? &st : nullptr;
        };

        auto evalParam = [&](const char* key, float fallback) -> float {
            float base = paramFloat(params, key, fallback);
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return base;
            const auto cableIt = nodeIt->second.find(key);
            if (cableIt == nodeIt->second.end() || cableIt->second >= numNodes) return base;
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
        const auto nodeStart = logTiming ? std::chrono::steady_clock::now()
                                         : std::chrono::steady_clock::time_point{};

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

        const QImage* producedPtr = nullptr;
        if (node.type == "particle_render") {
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
            type.font = paramString(params, "font", "Segoe UI");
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
            if (node.type != "solid" && node.type != "gradient" &&
                node.type != "checker" && node.type != "strobe") {
                output.fill(Qt::transparent);
            }
            QPainter painter(&output);
            painter.setRenderHint(QPainter::Antialiasing, true);

            if (node.type == "solid") {
                painter.fillRect(output.rect(), paramColor(params, "color", "#80FFD2"));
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
                const double posX = evalParam("pos_x", 0.0f) * width / 100.0;
                const double posY = evalParam("pos_y", 0.0f) * height / 100.0;
                const double scale =
                    clamp(evalParam("scale", 100.0f), 0.0f, 400.0f) / 100.0;
                const double rotation = evalParam("rotation", 0.0f);

                // If the upstream node is a vector Shape or Pattern, render it directly in
                // vector space with (posX, posY, scale, rotation) so scaling/rotating never
                // crops against an intermediate bitmap frame boundary!
                bool handledVector = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cableIt = nodeIt->second.find("in");
                    if (cableIt != nodeIt->second.end() && cableIt->second < numNodes) {
                        const size_t srcIdx = cableIt->second;
                        const core::NodeGraphNode& srcNode = graph.nodes[srcIdx];
                        const NodeTypeSpec* srcSpec = pool.nodeSpecs[srcIdx];
                        if (srcNode.type == "shape") {
                            paintVectorShape(painter, srcIdx, srcNode.params, srcSpec, posX, posY,
                                             scale, scale, rotation);
                            handledVector = true;
                        } else if (srcNode.type == "pattern") {
                            paintVectorPattern(painter, output.rect(), srcIdx, srcNode.params,
                                               srcSpec, posX, posY, scale, scale, rotation);
                            handledVector = true;
                        }
                    }
                }
                if (!handledVector) {
                    const QImage& input = inputImage("in");
                    if (!input.isNull()) {
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        painter.translate(width * 0.5 + clipXform.posXNorm * width + posX,
                                          height * 0.5 + clipXform.posYNorm * height + posY);
                        painter.rotate(static_cast<double>(clipXform.rotationDeg) + rotation);
                        painter.scale(static_cast<double>(clipXform.scaleX) * scale,
                                      static_cast<double>(clipXform.scaleY) * scale);
                        painter.drawImage(-width * 0.5, -height * 0.5, input);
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
                                           ? cachedSvg(document, width, height, fit)
                                           : [&] {
                                                 const QImage fromFile = cachedSvgFile(
                                                     path, width, height, fit);
                                                 return fromFile.isNull()
                                                            ? cachedSvg(document, width,
                                                                        height, fit)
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
                        double alpha = std::clamp(norm * 3.5, 0.0, 1.0);
                        if (outlineOnly) {
                            const double ring = std::fabs(std::sin(norm * 12.0));
                            alpha *= (norm < 0.22 || ring > 0.85) ? 1.0 : 0.08;
                        }
                        const int a = static_cast<int>(alpha * 255.0);
                        const int r = static_cast<int>(((colBR + dColR * norm) * a) / 255.0);
                        const int g = static_cast<int>(((colBG + dColG * norm) * a) / 255.0);
                        const int b = static_cast<int>(((colBB + dColB * norm) * a) / 255.0);
                        scan[x] = qRgba(r, g, b, a);
                    }
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(output.rect(), mbImg);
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
        if (logTiming) {
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - nodeStart)
                                  .count();
            if (ms >= 1.5) std::fprintf(stderr, "nodes: %s %.1f ms\n", node.type.c_str(), ms);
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

/// Lazily allocates ONLY the DSP/sequencer engine actually used by this node's type,
/// reducing per-node memory from ~5.7 MB (all 22 delay/granular buffers inline) to ~600 bytes.
struct AudioNodeState {
    AudioNodeState() = default;
    AudioNodeState(AudioNodeState&&) noexcept = default;
    AudioNodeState& operator=(AudioNodeState&&) noexcept = default;

    std::string boundType;
    double phase = 0.0;
    float filter = 0.0f;
    float filterRight = 0.0f;
    float envelope = 0.0f;
    double envelopeTime = 0.0;
    int lastTrigger = -1;
    uint32_t rng = 0x12345678u;
    int midiPitch = -1;
    double midiPhase = 0.0;
    float midiEnv = 0.0f;
    float midiVelocity = 0.8f;
    bool clockStarted = false;
    float visualPulse = 0.0f;

    std::unique_ptr<core::MidiSequencerEngine> sequencer;
    std::unique_ptr<core::DrumSequencerEngine> drumSequencer;
    std::unique_ptr<core::EuclideanSequencerEngine> euclideanSequencer;
    std::unique_ptr<core::M185SequencerEngine> m185Sequencer;
    std::unique_ptr<core::BasslineGeneratorEngine> bassline;
    std::unique_ptr<core::PolySynthEngine> polySynth;
    std::unique_ptr<core::DrumSynthEngine> drumSynth;
    std::unique_ptr<core::DrumPlayerEngine> drumPlayer;
    std::unique_ptr<core::KarplusStrongEngine> karplusStrong;
    std::unique_ptr<core::ModelDSynthEngine> modelDSynth;
    std::unique_ptr<core::LiveGranulatorEngine> granulator;
    std::unique_ptr<core::StutterEngine> stutter;
    std::unique_ptr<core::FreeverbEngine> freeverb;
    std::unique_ptr<core::MultitapDelayEngine> multitapDelay;
    std::unique_ptr<core::PumperEngine> pumper;
    std::unique_ptr<core::MetallicResonatorEngine> metallic;
    std::unique_ptr<core::WavetableSynthEngine> wavetable;
    std::unique_ptr<core::TransientShaperEngine> transientShaper;
    std::unique_ptr<core::AudioAnalyzeEngine> audioAnalyze;
    std::unique_ptr<core::BouncingBallsEngine> bouncingBalls;
    std::unique_ptr<core::ChorderEngine> chorder;
    std::unique_ptr<core::ArpeggiatorEngine> arpeggiator;
    std::unique_ptr<core::NoteEchoEngine> noteEcho;

    std::array<core::SampleMidiEvent, 128> midiBlockEvents{};
    size_t midiBlockEventCount = 0;
    size_t midiEventCursor = 0;
    float seqModOut = 0.0f;
    uint64_t hwMidiCursor = 0;
    bool hwMidiCursorInit = false;

    template <typename T>
    static T& ensure(std::unique_ptr<T>& ptr) {
        if (!ptr) ptr = std::make_unique<T>();
        return *ptr;
    }
};

struct MidiPreviewNote {
    int pitch = 60;
    double start = 0.0;
    double length = 0.25;
    float velocity = 0.8f;
};

enum class WaveKind : uint8_t { Sine = 0, Saw = 1, Square = 2 };

WaveKind parseWaveKind(const core::json& params, const char* key) {
    const QString kind = paramString(params, key, "sine");
    if (kind == QStringLiteral("square")) return WaveKind::Square;
    if (kind == QStringLiteral("saw")) return WaveKind::Saw;
    return WaveKind::Sine;
}

float waveformKind(WaveKind kind, double phase) {
    const double wrapped = phase - std::floor(phase);
    if (kind == WaveKind::Square) return wrapped < 0.5 ? 1.0f : -1.0f;
    if (kind == WaveKind::Saw) return static_cast<float>(wrapped * 2.0 - 1.0);
    return static_cast<float>(std::sin(wrapped * 2.0 * 3.14159265358979));
}

enum class AudioOpKind : uint8_t {
    MidiClip,
    Sequencer,
    DrumSequencer,
    EuclideanSequencer,
    M185Sequencer,
    Bassline,
    Synth,
    DrumSynth,
    DrumPlayer,
    KarplusStrong,
    ModelD,
    Granulator,
    Stutter,
    Reverb,
    MultitapDelay,
    Pumper,
    Metallic,
    Wavetable,
    TransientShaper,
    AudioAnalyze,
    Lfo,
    Envelope,
    Oscillator,
    AudioNoise,
    Filter,
    Gain,
    AudioOutput
};

struct PreparedAudioOp {
    size_t index = 0;
    AudioOpKind kind = AudioOpKind::Lfo;
    WaveKind wave = WaveKind::Sine;
    float p0 = 0.0f;
    float p1 = 0.0f;
    float p2 = 0.0f;
    float p3 = 0.0f;
    int inPort = -1;
    int modPortA = -1;
    int modPortB = -1;
    int modPortC = -1;
};

enum class MidiStageKind : uint8_t {
    MidiIn,
    Sequencer,
    DrumSequencer,
    EuclideanSequencer,
    M185Sequencer,
    Bassline,
    BouncingBalls,
    Chorder,
    Arpeggiator,
    NoteEcho
};

struct PreparedMidiStage {
    size_t index = 0;
    MidiStageKind kind = MidiStageKind::Sequencer;
    int inPort = -1;
    float swing = 0.0f;
    uint8_t midiInSource = 0; ///< 0=clip_and_hw, 1=clip, 2=hardware
    int midiInChannel = 0;    ///< 0=Omni, 1..16
    int midiInTranspose = 0;
    float midiInVelGain = 1.0f;
};

struct PreparedMidiRoute {
    size_t destination = 0;
    size_t source = 0;
    std::string device;
    int channel = 0;
    double offsetSec = 0.0;
    double clipLoopBeats = 4.0;
    bool sourceIsMidiClip = false;
};

struct PreparedClockRoute {
    size_t nodeIndex = 0;
    std::string device;
};

struct ScheduledOutMidi {
    double beat = 0.0;
    size_t routeIdx = 0;
    uint8_t bytes[3] = {0, 0, 0};
    uint8_t length = 0;
};

/// Pre-compiled audio/MIDI execution plan and reusable scratch buffers built ONCE per
/// `graphVersion` change so `renderAudioBlock()` performs zero JSON lookups, zero engine
/// re-configurations, and zero heap allocations on the 48 kHz real-time thread.
struct PreparedAudioPlan {
    uint64_t version = 0;
    bool hasAudioOutput = false;
    std::vector<std::vector<MidiPreviewNote>> midiNotes;
    std::vector<PreparedMidiRoute> routes;
    std::vector<PreparedClockRoute> clockRoutes;
    std::vector<PreparedMidiStage> midiStages;
    std::vector<PreparedAudioOp> ops;

    // Reusable per-block scratch buffers (capacity preserved across blocks).
    std::vector<float> values;
    std::vector<float> valuesRight;
    std::vector<float> blockPeaks;
    std::vector<ScheduledOutMidi> midiOutEvents;
    std::vector<core::ScheduledMidiEvent> seqScratchIn;
    std::vector<core::ScheduledMidiEvent> seqScratchOut;
};

struct AudioBlock {
    float left = 0.0f;
    float right = 0.0f;
};

void prepareAudioPlan(const CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan) {
    const NodeGraph& graph = compiled.graph;
    const size_t n = graph.nodes.size();
    if (states.size() != n) states.resize(n);

    plan.version = graphVersion;
    plan.hasAudioOutput = false;
    plan.midiNotes.assign(n, {});
    plan.routes.clear();
    plan.clockRoutes.clear();
    plan.midiStages.clear();
    plan.ops.clear();
    plan.ops.reserve(compiled.order.size());

    auto resolveInputIdx = [&](size_t index, const char* port) -> int {
        const auto nodeIt = compiled.inputs.find(index);
        if (nodeIt == compiled.inputs.end()) return -1;
        const auto cableIt = nodeIt->second.find(port);
        if (cableIt == nodeIt->second.end()) return -1;
        return static_cast<int>(cableIt->second);
    };

    auto isBlockSequencer = [&](int portIdx) -> bool {
        if (portIdx < 0 || static_cast<size_t>(portIdx) >= n) return false;
        const std::string& t = graph.nodes[static_cast<size_t>(portIdx)].type;
        return t == "midi_in" || t == "midi_layer" || t == "sequencer" ||
               t == "drum_sequencer" || t == "euclidean_sequencer" || t == "m185_sequencer" ||
               t == "bassline_generator" || t == "bouncing_balls" || t == "chorder" ||
               t == "arpeggiator" || t == "note_echo";
    };

    std::set<std::string> seenClockDevices;
    for (size_t index = 0; index < n; ++index) {
        const core::NodeGraphNode& node = graph.nodes[index];
        if (states[index].boundType != node.type) {
            states[index] = AudioNodeState{};
            states[index].boundType = node.type;
        }
        if (core::compiledNodeBypassed(compiled, index)) continue;
        if (node.type == "audio_output") {
            plan.hasAudioOutput = true;
        } else if (node.type == "midi_clip" && node.data.is_object()) {
            const auto it = node.data.find("notes");
            if (it != node.data.end() && it->is_array()) {
                for (const core::json& item : *it) {
                    if (!item.is_object()) continue;
                    MidiPreviewNote note;
                    note.pitch = item.value("pitch", 60);
                    note.start = item.value("start", 0.0);
                    note.length = item.value("length", 0.25);
                    note.velocity = item.value("velocity", 0.8f);
                    plan.midiNotes[index].push_back(note);
                }
            }
        } else if (node.type == "midi_out") {
            const int srcIdx = resolveInputIdx(index, "notes");
            if (srcIdx >= 0 && static_cast<size_t>(srcIdx) < n) {
                PreparedMidiRoute route;
                route.destination = index;
                route.source = static_cast<size_t>(srcIdx);
                route.device = node.data.is_object()
                                   ? node.data.value("device", std::string())
                                   : std::string();
                route.channel =
                    std::clamp(static_cast<int>(std::lround(paramFloat(node.params, "channel", 1.0f))),
                               1, 16) -
                    1;
                route.offsetSec =
                    static_cast<double>(paramFloat(node.params, "offset_ms", 0.0f)) / 1000.0;
                const core::NodeGraphNode& srcNode = graph.nodes[route.source];
                route.sourceIsMidiClip = (srcNode.type == "midi_clip");
                if (route.sourceIsMidiClip) {
                    route.clipLoopBeats = std::clamp(
                        static_cast<double>(paramFloat(srcNode.params, "length_beats", 4.0f)), 0.25,
                        64.0);
                }
                plan.routes.push_back(std::move(route));
            }
        } else if (node.type == "midi_clock_out") {
            const std::string device =
                node.data.is_object() ? node.data.value("device", std::string()) : std::string();
            if (!device.empty() && seenClockDevices.insert(device).second) {
                plan.clockRoutes.push_back(PreparedClockRoute{index, device});
            }
        }
    }

    // Configure topological MIDI stages & Audio DSP operators once for this `graphVersion`.
    for (size_t index : compiled.order) {
        if (index >= n) continue;
        if (core::compiledNodeBypassed(compiled, index)) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Audio) continue;
        const core::json& params = node.params;
        AudioNodeState& state = states[index];

        if (node.type == "midi_in" || node.type == "midi_layer") {
            const QString srcMode = paramString(params, "source", "clip_and_hw");
            PreparedMidiStage ms;
            ms.index = index;
            ms.kind = MidiStageKind::MidiIn;
            // `MIDI Layer` always reads the DAW MIDI Clip editor data attached to this clip.
            ms.midiInSource = (node.type == "midi_layer") ? 1
                              : (srcMode == QStringLiteral("clip"))       ? 1
                              : (srcMode == QStringLiteral("hardware")) ? 2
                                                                        : 0;
            ms.midiInChannel =
                std::clamp(static_cast<int>(std::lround(paramFloat(params, "channel", 0.0f))), 0, 16);
            ms.midiInTranspose =
                std::clamp(static_cast<int>(std::lround(paramFloat(params, "transpose", 0.0f))), -24, 24);
            ms.midiInVelGain = clamp(paramFloat(params, "vel_gain", 1.0f), 0.1f, 2.0f);
            plan.midiStages.push_back(ms);
        } else if (node.type == "sequencer") {
            core::SequencerConfig seqCfg = core::sequencerConfigFromJson(params);
            AudioNodeState::ensure(state.sequencer).configure(seqCfg);
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::Sequencer, -1, seqCfg.swing});
        } else if (node.type == "drum_sequencer") {
            AudioNodeState::ensure(state.drumSequencer)
                .configure(core::drumSequencerConfigFromJson(params, node.data));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::DrumSequencer, -1, 0.0f});
        } else if (node.type == "euclidean_sequencer") {
            AudioNodeState::ensure(state.euclideanSequencer)
                .configure(core::euclideanSequencerConfigFromJson(params));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::EuclideanSequencer, -1, 0.0f});
        } else if (node.type == "m185_sequencer") {
            AudioNodeState::ensure(state.m185Sequencer)
                .configure(core::m185SequencerConfigFromJson(params, node.data));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::M185Sequencer, -1, 0.0f});
        } else if (node.type == "bassline_generator") {
            AudioNodeState::ensure(state.bassline)
                .configure(core::basslineConfigFromJson(params));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::Bassline, -1, 0.0f});
        } else if (node.type == "bouncing_balls") {
            AudioNodeState::ensure(state.bouncingBalls)
                .configure(core::bouncingBallsConfigFromJson(params));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::BouncingBalls, -1, 0.0f});
        } else if (node.type == "chorder") {
            AudioNodeState::ensure(state.chorder).configure(core::chorderConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::Chorder, resolveInputIdx(index, "in"), 0.0f});
        } else if (node.type == "arpeggiator") {
            AudioNodeState::ensure(state.arpeggiator)
                .configure(core::arpeggiatorConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::Arpeggiator, resolveInputIdx(index, "in"), 0.0f});
        } else if (node.type == "note_echo") {
            AudioNodeState::ensure(state.noteEcho).configure(core::noteEchoConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::NoteEcho, resolveInputIdx(index, "in"), 0.0f});
        }

        PreparedAudioOp op;
        op.index = index;
        if (node.type == "midi_clip") {
            op.kind = AudioOpKind::MidiClip;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = std::clamp(paramFloat(params, "length_beats", 4.0f), 0.25f, 64.0f);
            op.p1 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "sequencer") {
            op.kind = AudioOpKind::Sequencer;
            op.wave = (paramString(params, "mode", "drum") == QStringLiteral("bassline"))
                          ? WaveKind::Saw
                          : WaveKind::Sine;
            op.p0 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "midi_in" || node.type == "midi_layer" ||
                   node.type == "drum_sequencer" || node.type == "bouncing_balls" ||
                   node.type == "chorder" || node.type == "arpeggiator" ||
                   node.type == "note_echo") {
            op.kind = AudioOpKind::DrumSequencer;
        } else if (node.type == "euclidean_sequencer") {
            op.kind = AudioOpKind::EuclideanSequencer;
        } else if (node.type == "m185_sequencer") {
            op.kind = AudioOpKind::M185Sequencer;
        } else if (node.type == "bassline_generator") {
            op.kind = AudioOpKind::Bassline;
            op.modPortA = resolveInputIdx(index, "tone_mod");
            op.modPortB = resolveInputIdx(index, "reso_mod");
            op.modPortC = resolveInputIdx(index, "drive_mod");
        } else if (node.type == "synth") {
            op.kind = AudioOpKind::Synth;
            AudioNodeState::ensure(state.polySynth).configure(core::polySynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "env_mod");
        } else if (node.type == "drum_synth") {
            op.kind = AudioOpKind::DrumSynth;
            AudioNodeState::ensure(state.drumSynth).configure(core::drumSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pitch_mod");
            op.modPortB = resolveInputIdx(index, "decay_mod");
            op.modPortC = resolveInputIdx(index, "drive_mod");
        } else if (node.type == "drum_player") {
            op.kind = AudioOpKind::DrumPlayer;
            AudioNodeState::ensure(state.drumPlayer)
                .configure(core::drumPlayerConfigFromJson(params, node.data));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "pan_mod");
            op.modPortC = resolveInputIdx(index, "start_mod");
        } else if (node.type == "karplus_strong") {
            op.kind = AudioOpKind::KarplusStrong;
            AudioNodeState::ensure(state.karplusStrong)
                .configure(core::karplusStrongConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "audio_in");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
            op.modPortC = resolveInputIdx(index, "filter_mod");
        } else if (node.type == "model_d") {
            op.kind = AudioOpKind::ModelD;
            AudioNodeState::ensure(state.modelDSynth)
                .configure(core::modelDSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "drive");
        } else if (node.type == "granulator") {
            op.kind = AudioOpKind::Granulator;
            AudioNodeState::ensure(state.granulator)
                .configure(core::liveGranulatorConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "length_mod");
            op.modPortC = resolveInputIdx(index, "pos_mod");
        } else if (node.type == "stutter") {
            op.kind = AudioOpKind::Stutter;
            AudioNodeState::ensure(state.stutter).configure(core::stutterConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "trigger");
            op.modPortB = resolveInputIdx(index, "speed_mod");
        } else if (node.type == "reverb") {
            op.kind = AudioOpKind::Reverb;
            AudioNodeState::ensure(state.freeverb).configure(core::freeverbConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "room_mod");
            op.modPortB = resolveInputIdx(index, "wet_mod");
        } else if (node.type == "multitap_delay") {
            op.kind = AudioOpKind::MultitapDelay;
            AudioNodeState::ensure(state.multitapDelay)
                .configure(core::multitapDelayConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "time_mod");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
        } else if (node.type == "pumper") {
            op.kind = AudioOpKind::Pumper;
            AudioNodeState::ensure(state.pumper).configure(core::pumperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "amount_mod");
        } else if (node.type == "metallic") {
            op.kind = AudioOpKind::Metallic;
            AudioNodeState::ensure(state.metallic)
                .configure(core::metallicResonatorConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "decay_mod");
            op.modPortB = resolveInputIdx(index, "hardness_mod");
            op.modPortC = resolveInputIdx(index, "inharm_mod");
        } else if (node.type == "wavetable") {
            op.kind = AudioOpKind::Wavetable;
            AudioNodeState::ensure(state.wavetable)
                .configure(core::wavetableSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pos_mod");
            op.modPortB = resolveInputIdx(index, "warp_mod");
            op.modPortC = resolveInputIdx(index, "cutoff_mod");
        } else if (node.type == "transient_shaper") {
            op.kind = AudioOpKind::TransientShaper;
            AudioNodeState::ensure(state.transientShaper)
                .configure(core::transientShaperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "attack_mod");
            op.modPortB = resolveInputIdx(index, "sustain_mod");
        } else if (node.type == "audio_analyze") {
            op.kind = AudioOpKind::AudioAnalyze;
            AudioNodeState::ensure(state.audioAnalyze)
                .configure(core::audioAnalyzeConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
        } else if (node.type == "lfo") {
            op.kind = AudioOpKind::Lfo;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "rate", 0.5f);
            op.p1 = paramFloat(params, "depth", 1.0f);
        } else if (node.type == "envelope") {
            op.kind = AudioOpKind::Envelope;
            op.p0 = std::max(0.125f, paramFloat(params, "beats", 1.0f));
            op.p1 = std::max(0.001f, paramFloat(params, "attack", 0.01f));
            op.p2 = std::max(0.001f, paramFloat(params, "decay", 0.18f));
            op.p3 = clamp(paramFloat(params, "sustain", 0.65f), 0.0f, 1.0f);
        } else if (node.type == "oscillator") {
            op.kind = AudioOpKind::Oscillator;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "freq", 220.0f);
            op.p1 = paramFloat(params, "gain", 0.4f);
            op.modPortA = resolveInputIdx(index, "freq");
            op.modPortB = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_noise") {
            op.kind = AudioOpKind::AudioNoise;
            op.p0 = paramFloat(params, "gain", 0.15f);
        } else if (node.type == "filter") {
            op.kind = AudioOpKind::Filter;
            op.p0 = paramFloat(params, "cutoff", 1400.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "cutoff");
        } else if (node.type == "gain") {
            op.kind = AudioOpKind::Gain;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_output") {
            op.kind = AudioOpKind::AudioOutput;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.p1 = paramFloat(params, "pan", 0.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
            op.modPortB = resolveInputIdx(index, "pan");
        } else {
            continue;
        }
        plan.ops.push_back(op);
    }
}

void renderAudioBlock(const CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan,
                      double startTime, double bpm, double rate, size_t sampleRate,
                      std::vector<float>& left, std::vector<float>& right,
                      LiveAudioTelemetry* telemetry = nullptr,
                      const core::MidiClipData* clipMidi = nullptr) {
    const NodeGraph& graph = compiled.graph;
    const size_t numNodes = graph.nodes.size();
    if (plan.version != graphVersion || states.size() != numNodes) {
        prepareAudioPlan(compiled, graphVersion, states, plan);
    }

    plan.values.assign(numNodes, 0.0f);
    plan.valuesRight.assign(numNodes, 0.0f);
    plan.blockPeaks.assign(numNodes, 0.0f);
    std::vector<float>& values = plan.values;
    std::vector<float>& valuesRight = plan.valuesRight;
    std::vector<float>& blockPeaks = plan.blockPeaks;

    // 1. Evaluate all MIDI sequencers, MIDI FX chains, and external MIDI destinations once per block.
    const double endBeat =
        (startTime + static_cast<double>(left.size()) * rate / static_cast<double>(sampleRate)) *
        bpm / 60.0;
    if (bpm > 0.0 && rate > 0.0 && !left.empty()) {
        const double beatsPerSecond = bpm * rate / 60.0;
        const double startBeat = startTime * bpm / 60.0;
        constexpr uint32_t kPpq = 960u;
        const uint64_t startTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(startBeat * kPpq)));
        const uint64_t endTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(endBeat * kPpq)));
        const double tickSpan =
            static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

        plan.midiOutEvents.clear();

        auto recordBlockEvents = [&](size_t index, AudioNodeState& state,
                                     const core::ScheduledMidiEvent* evPtr, size_t evCount,
                                     bool drumNoteOnOnly) {
            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            for (size_t e = 0; e < evCount; ++e) {
                const core::ScheduledMidiEvent& sev = evPtr[e];
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel =
                        (sev.execute_tick > startTick)
                            ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                            : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))), 0,
                        static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                    state.visualPulse = std::max(state.visualPulse, state.midiVelocity);
                } else if (!drumNoteOnOnly &&
                           sev.type == core::ScheduledMidiEvent::Type::NoteOff &&
                           state.midiPitch == static_cast<int>(sev.data1)) {
                    state.midiPitch = -1;
                }
                for (size_t rIdx = 0; rIdx < plan.routes.size(); ++rIdx) {
                    const PreparedMidiRoute& route = plan.routes[rIdx];
                    if (route.source != index || route.device.empty()) continue;
                    ScheduledOutMidi outEv;
                    outEv.beat =
                        static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.routeIdx = rIdx;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    if (sev.type == core::ScheduledMidiEvent::Type::NoteOn)
                        outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    else if (drumNoteOnOnly)
                        outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff)
                        outEv.bytes[0] = static_cast<uint8_t>(0x80u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::ControlChange)
                        outEv.bytes[0] = static_cast<uint8_t>(0xB0u | ch);
                    else
                        continue;
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    plan.midiOutEvents.push_back(outEv);
                }
            }
        };

        // Evaluate all sequencers & MIDI FX chains in topological `compiled.order`.
        for (const PreparedMidiStage& stage : plan.midiStages) {
            AudioNodeState& state = states[stage.index];
            state.visualPulse *= 0.86f;
            plan.seqScratchOut.clear();

            switch (stage.kind) {
            case MidiStageKind::MidiIn: {
                // 1. Read from DAW `MIDI Clip` panel notes (`clipMidi`) across [startBeat, endBeat)
                if ((stage.midiInSource == 0 || stage.midiInSource == 1) && clipMidi &&
                    !clipMidi->notes.empty()) {
                    const double loop = std::max(0.25, static_cast<double>(clipMidi->length_beats));
                    const long long firstPass =
                        static_cast<long long>(std::floor(startBeat / loop)) - 1;
                    const long long lastPass =
                        static_cast<long long>(std::floor(endBeat / loop)) + 1;
                    for (long long pass = firstPass; pass <= lastPass; ++pass) {
                        const double base = static_cast<double>(pass) * loop;
                        for (size_t ni = 0; ni < clipMidi->notes.size(); ++ni) {
                            const core::MidiClipNote& n = clipMidi->notes[ni];
                            if (n.start < 0.0 || n.start >= loop) continue;
                            if (!core::midiClipNotePassesChance(n.chance, pass, ni, n.pitch))
                                continue;
                            const double onBeat = base + n.start;
                            const double offBeat = onBeat + std::max(0.01, n.length);
                            const int pt = std::clamp(n.pitch + stage.midiInTranspose, 0, 127);
                            if (onBeat >= startBeat && onBeat < endBeat) {
                                core::ScheduledMidiEvent sev;
                                sev.execute_tick = static_cast<uint64_t>(
                                    std::max<long long>(0, std::llround(onBeat * kPpq)));
                                sev.type = core::ScheduledMidiEvent::Type::NoteOn;
                                sev.data1 = static_cast<uint8_t>(pt);
                                sev.data2 = static_cast<uint8_t>(std::clamp(
                                    static_cast<int>(std::lround(n.velocity * stage.midiInVelGain * 127.0f)),
                                    1, 127));
                                plan.seqScratchOut.push_back(sev);
                            }
                            if (offBeat >= startBeat && offBeat < endBeat) {
                                core::ScheduledMidiEvent sev;
                                sev.execute_tick = static_cast<uint64_t>(
                                    std::max<long long>(0, std::llround(offBeat * kPpq)));
                                sev.type = core::ScheduledMidiEvent::Type::NoteOff;
                                sev.data1 = static_cast<uint8_t>(pt);
                                sev.data2 = 0;
                                plan.seqScratchOut.push_back(sev);
                            }
                        }
                    }
                }
                // 2. Read from WinMM Hardware MIDI Input
                if (stage.midiInSource == 0 || stage.midiInSource == 2) {
                    if (!state.hwMidiCursorInit) {
                        state.hwMidiCursor = MidiInput::instance().currentCursor();
                        state.hwMidiCursorInit = true;
                    }
                    std::array<HardwareMidiMessage, 64> hw{};
                    const size_t hwN = MidiInput::instance().readMessages(
                        state.hwMidiCursor, hw.data(), hw.size());
                    for (size_t h = 0; h < hwN; ++h) {
                        const int ch = (hw[h].status & 0x0Fu) + 1;
                        if (stage.midiInChannel > 0 && stage.midiInChannel != ch) continue;
                        const uint8_t high = hw[h].status & 0xF0u;
                        const int pt = std::clamp(static_cast<int>(hw[h].data1) + stage.midiInTranspose, 0, 127);
                        if (high == 0x90u && hw[h].data2 > 0) {
                            core::ScheduledMidiEvent sev;
                            sev.execute_tick = startTick;
                            sev.type = core::ScheduledMidiEvent::Type::NoteOn;
                            sev.channel = static_cast<uint8_t>(ch - 1);
                            sev.data1 = static_cast<uint8_t>(pt);
                            sev.data2 = static_cast<uint8_t>(std::clamp(
                                static_cast<int>(std::lround(hw[h].data2 * stage.midiInVelGain)), 1, 127));
                            plan.seqScratchOut.push_back(sev);
                        } else if (high == 0x80u || (high == 0x90u && hw[h].data2 == 0)) {
                            core::ScheduledMidiEvent sev;
                            sev.execute_tick = startTick;
                            sev.type = core::ScheduledMidiEvent::Type::NoteOff;
                            sev.channel = static_cast<uint8_t>(ch - 1);
                            sev.data1 = static_cast<uint8_t>(pt);
                            sev.data2 = 0;
                            plan.seqScratchOut.push_back(sev);
                        }
                    }
                }
                if (!plan.seqScratchOut.empty()) {
                    std::sort(plan.seqScratchOut.begin(), plan.seqScratchOut.end(),
                              [](const core::ScheduledMidiEvent& a, const core::ScheduledMidiEvent& b) {
                                  return a.execute_tick < b.execute_tick;
                              });
                }
                state.seqModOut = (state.midiPitch >= 0)
                                      ? std::clamp(state.midiPitch / 127.0f, 0.0f, 1.0f)
                                      : 0.0f;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Sequencer: {
                if (!state.sequencer) break;
                core::ClockContext clockCtx;
                clockCtx.bpm = bpm;
                clockCtx.ppq = kPpq;
                clockCtx.current_tick = startTick;
                clockCtx.step_index = static_cast<uint32_t>(startTick / (kPpq / 4u));
                clockCtx.bar_phase = static_cast<float>(std::fmod(startBeat / 4.0, 1.0));
                clockCtx.is_playing = true;
                clockCtx.swing_amount = stage.swing;

                std::array<core::ScheduledMidiEvent, 128> seqEvents{};
                core::ModulationPacket modPacket{};
                const size_t evCount = state.sequencer->evaluateTickRange(
                    clockCtx, startTick, endTick, seqEvents.data(), seqEvents.size(), &modPacket);
                state.seqModOut = modPacket.value;
                recordBlockEvents(stage.index, state, seqEvents.data(), evCount, false);
                break;
            }
            case MidiStageKind::DrumSequencer: {
                if (!state.drumSequencer) break;
                int curStep = 0;
                float modOut = 0.0f;
                state.drumSequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, curStep, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), true);
                break;
            }
            case MidiStageKind::EuclideanSequencer: {
                if (!state.euclideanSequencer) break;
                float modOut = 0.0f;
                state.euclideanSequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                            plan.seqScratchOut, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::M185Sequencer: {
                if (!state.m185Sequencer) break;
                int stageIdx = 0;
                float modOut = 0.0f;
                state.m185Sequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, stageIdx, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Bassline: {
                if (!state.bassline) break;
                float modOut = state.seqModOut;
                state.bassline->evaluateTickRange(startTick, endTick, kPpq,
                                                  plan.seqScratchOut, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::BouncingBalls: {
                if (!state.bouncingBalls) break;
                float modOut = 0.0f;
                state.bouncingBalls->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Chorder:
            case MidiStageKind::Arpeggiator:
            case MidiStageKind::NoteEcho: {
                plan.seqScratchIn.clear();
                if (stage.inPort >= 0 && static_cast<size_t>(stage.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(stage.inPort)];
                    for (size_t e = 0; e < srcState.midiBlockEventCount; ++e) {
                        plan.seqScratchIn.push_back(srcState.midiBlockEvents[e].event);
                    }
                }
                if (stage.kind == MidiStageKind::Chorder && state.chorder) {
                    state.chorder->processBlock(startTick, endTick, plan.seqScratchIn,
                                                plan.seqScratchOut);
                } else if (stage.kind == MidiStageKind::Arpeggiator && state.arpeggiator) {
                    float modOut = 0.0f;
                    state.arpeggiator->processBlock(startTick, endTick, kPpq, plan.seqScratchIn,
                                                    plan.seqScratchOut, modOut);
                    state.seqModOut = modOut;
                } else if (stage.kind == MidiStageKind::NoteEcho && state.noteEcho) {
                    state.noteEcho->processBlock(startTick, endTick, kPpq, plan.seqScratchIn,
                                                 plan.seqScratchOut);
                }
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            }
        }

        // Schedule external MIDI Out events from `midi_clip` nodes.
        for (size_t rIdx = 0; rIdx < plan.routes.size(); ++rIdx) {
            const PreparedMidiRoute& route = plan.routes[rIdx];
            if (!route.sourceIsMidiClip || route.device.empty() || route.source >= numNodes)
                continue;
            const double loop = route.clipLoopBeats;
            const int channel = route.channel;

            auto addEvent = [&](double evBeat, int pitch, int velocity, bool on) {
                if (evBeat < startBeat || evBeat >= endBeat) return;
                ScheduledOutMidi ev;
                ev.beat = evBeat;
                ev.routeIdx = rIdx;
                ev.bytes[0] = static_cast<uint8_t>((on ? 0x90 : 0x80) | channel);
                ev.bytes[1] = static_cast<uint8_t>(std::clamp(pitch, 0, 127));
                ev.bytes[2] = static_cast<uint8_t>(on ? std::clamp(velocity, 1, 127) : 0);
                ev.length = 3;
                plan.midiOutEvents.push_back(ev);
            };

            const long long firstPass =
                static_cast<long long>(std::floor(startBeat / loop)) - 1;
            const long long lastPass =
                static_cast<long long>(std::floor(endBeat / loop)) + 1;
            for (long long pass = firstPass; pass <= lastPass; ++pass) {
                const double base = static_cast<double>(pass) * loop;
                for (const MidiPreviewNote& note : plan.midiNotes[route.source]) {
                    if (note.start < 0.0 || note.start >= loop) continue;
                    const double onBeat = base + note.start;
                    const double offBeat = onBeat + std::max(0.01, note.length);
                    addEvent(onBeat, note.pitch,
                             static_cast<int>(std::lround(note.velocity * 127.0)), true);
                    addEvent(offBeat, note.pitch, 0, false);
                }
            }
        }

        if (!plan.midiOutEvents.empty()) {
            std::sort(plan.midiOutEvents.begin(), plan.midiOutEvents.end(),
                      [](const ScheduledOutMidi& a, const ScheduledOutMidi& b) {
                          return a.beat < b.beat;
                      });
            for (const ScheduledOutMidi& event : plan.midiOutEvents) {
                const PreparedMidiRoute& route = plan.routes[event.routeIdx];
                const double delay = (event.beat - startBeat) / beatsPerSecond + route.offsetSec;
                MidiOutput::instance().send(route.device, event.bytes, event.length,
                                            std::max(0.0, delay));
            }
        }

        for (const PreparedClockRoute& cr : plan.clockRoutes) {
            AudioNodeState& state = states[cr.nodeIndex];
            if (!state.clockStarted) {
                const uint8_t start = 0xFA;
                MidiOutput::instance().send(cr.device, &start, 1, 0.0);
                state.clockStarted = true;
            }
            const long long firstPulse =
                static_cast<long long>(std::ceil(startBeat * 24.0));
            const long long lastPulse =
                static_cast<long long>(std::floor((endBeat - 1e-9) * 24.0));
            for (long long pulse = firstPulse; pulse <= lastPulse; ++pulse) {
                const double delay =
                    (static_cast<double>(pulse) / 24.0 - startBeat) / beatsPerSecond;
                const uint8_t tick = 0xF8;
                MidiOutput::instance().send(cr.device, &tick, 1, std::max(0.0, delay));
            }
        }
    }

    if (!plan.hasAudioOutput) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        if (telemetry) {
            const size_t cap = std::min(numNodes, LiveAudioTelemetry::kMaxNodes);
            for (size_t idx = 0; idx < cap; ++idx) {
                const AudioNodeState& st = states[idx];
                telemetry->nodeMod[idx].store(std::max(st.seqModOut, st.visualPulse),
                                              std::memory_order_relaxed);
            }
            telemetry->masterPeak.store(0.0f, std::memory_order_relaxed);
            telemetry->masterRms.store(0.0f, std::memory_order_relaxed);
            telemetry->version.store(graphVersion, std::memory_order_relaxed);
        }
        return;
    }

    // Reset per-block MIDI event cursors on all synth consumers before the sample loop.
    for (const PreparedAudioOp& op : plan.ops) {
        states[op.index].midiEventCursor = 0;
    }

    double time = startTime;
    const float srFloat = static_cast<float>(sampleRate);
    const float dt = 1.0f / srFloat;
    const double invSampleRate = 1.0 / static_cast<double>(sampleRate);
    const float maxCutoff = srFloat * 0.45f;
    const double beatStep = (rate * invSampleRate) * (bpm / 60.0);
    double curBeat = startTime * bpm / 60.0;

    float masterPeak = 0.0f;
    double masterSumSq = 0.0;

    for (size_t i = 0; i < left.size(); ++i) {
        const float beat = static_cast<float>(curBeat);
        AudioBlock mix;

        for (const PreparedAudioOp& op : plan.ops) {
            const size_t index = op.index;
            AudioNodeState& state = states[index];

            switch (op.kind) {
            case AudioOpKind::MidiClip: {
                const double lengthBeats = static_cast<double>(op.p0);
                const double localBeat =
                    beat - std::floor(beat / lengthBeats) * lengthBeats;
                int active = -1;
                int bestPitch = -1;
                const auto& clipNotes = plan.midiNotes[index];
                for (size_t n = 0; n < clipNotes.size(); ++n) {
                    const MidiPreviewNote& note = clipNotes[n];
                    if (localBeat >= note.start && localBeat < note.start + note.length &&
                        note.pitch >= bestPitch) {
                        active = static_cast<int>(n);
                        bestPitch = note.pitch;
                    }
                }
                if (active >= 0) {
                    const MidiPreviewNote& note = clipNotes[static_cast<size_t>(active)];
                    if (state.midiPitch != note.pitch) {
                        state.midiPitch = note.pitch;
                        state.midiPhase = 0.0;
                        state.midiEnv = 0.0f;
                    }
                    const double freq =
                        440.0 * std::pow(2.0, (note.pitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 80.0f);
                    values[index] =
                        waveformKind(op.wave, state.midiPhase) *
                        op.p1 * note.velocity * state.midiEnv;
                } else {
                    state.midiPitch = -1;
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 25.0f);
                    values[index] = 0.0f;
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Sequencer: {
                if (state.midiPitch >= 0) {
                    const double freq =
                        440.0 * std::pow(2.0, (state.midiPitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 120.0f);
                    values[index] = waveformKind(op.wave, state.midiPhase) *
                                    op.p0 * state.midiVelocity * state.midiEnv;
                } else {
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 28.0f);
                    if (state.midiEnv > 0.001f) {
                        values[index] = waveformKind(op.wave, state.midiPhase) *
                                        op.p0 * state.midiVelocity * state.midiEnv;
                    } else {
                        values[index] = state.seqModOut;
                    }
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSequencer:
            case AudioOpKind::EuclideanSequencer:
            case AudioOpKind::M185Sequencer: {
                values[index] = state.seqModOut;
                valuesRight[index] = state.seqModOut;
                break;
            }
            case AudioOpKind::Bassline: {
                if (state.bassline) {
                    while (state.midiEventCursor < state.midiBlockEventCount &&
                           state.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                        state.bassline->triggerEvent(
                            state.midiBlockEvents[state.midiEventCursor].event);
                        ++state.midiEventCursor;
                    }
                    const float toneMod =
                        op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                    const float resoMod =
                        op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                    const float driveMod =
                        op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                    values[index] = state.bassline->renderSample(srFloat, beat, toneMod,
                                                                 resoMod, driveMod);
                    state.seqModOut = state.bassline->lastEnvelope();
                } else {
                    values[index] = 0.0f;
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Synth: {
                core::PolySynthEngine& eng = *state.polySynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float envMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, cutMod, resMod, envMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSynth: {
                core::DrumSynthEngine& eng = *state.drumSynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float pitchMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float decayMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, pitchMod, decayMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumPlayer: {
                core::DrumPlayerEngine& eng = *state.drumPlayer;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float panMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float startMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f;
                float outR = 0.0f;
                eng.renderStereoSample(srFloat, outL, outR, speedMod, panMod, startMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::KarplusStrong: {
                core::KarplusStrongEngine& eng = *state.karplusStrong;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float audioIn =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float filtMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, audioIn, fbMod, filtMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::ModelD: {
                core::ModelDSynthEngine& eng = *state.modelDSynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, cutMod, resMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Granulator: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float lenMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float posMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.granulator->processStereoSample(srFloat, inL, inR, outL, outR, speedMod,
                                                      lenMod, posMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Stutter: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float trigMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float speedMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.stutter->processStereoSample(srFloat, bpm, beat, inL, inR, outL, outR,
                                                   trigMod, speedMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Reverb: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float roomMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float wetMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.freeverb->processStereoSample(inL, inR, outL, outR, roomMod, wetMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::MultitapDelay: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float timeMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.multitapDelay->processStereoSample(srFloat, bpm, inL, inR, outL, outR,
                                                         timeMod, fbMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Pumper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float amtMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.pumper->processStereoSample(beat, inL, inR, outL, outR, amtMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Metallic: {
                core::MetallicResonatorEngine& eng = *state.metallic;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float decMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float hardMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float inhMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, decMod, hardMod, inhMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Wavetable: {
                core::WavetableSynthEngine& eng = *state.wavetable;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float posMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float warpMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float cutMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, posMod, warpMod, cutMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::TransientShaper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float attMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float susMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.transientShaper->processStereoSample(srFloat, inL, inR, outL, outR, attMod,
                                                           susMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::AudioAnalyze: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                values[index] = state.audioAnalyze->processSample(srFloat, inL, inR);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Lfo: {
                state.phase += static_cast<double>(op.p0) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * op.p1;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Envelope: {
                const double interval = static_cast<double>(op.p0);
                const int trigger = static_cast<int>(std::floor(beat / interval));
                if (trigger != state.lastTrigger) {
                    state.lastTrigger = trigger;
                    state.envelopeTime = 0.0;
                }
                state.envelopeTime += dt;
                const float attack = op.p1;
                const float decay = op.p2;
                const float sustain = op.p3;
                const double t = state.envelopeTime;
                if (t < attack)
                    state.envelope = static_cast<float>(t / attack);
                else if (t < attack + decay) {
                    const float u = static_cast<float>((t - attack) / decay);
                    state.envelope = 1.0f + (sustain - 1.0f) * u;
                } else {
                    state.envelope = sustain;
                }
                values[index] = state.envelope;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Oscillator: {
                float freq = op.p0;
                const float freqMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                freq *= clamp(1.0f + freqMod, 0.05f, 8.0f);
                freq = clamp(freq, 10.0f, 12000.0f);
                float gain = op.p1;
                const float gainMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 1.0f;
                gain *= clamp(gainMod, 0.0f, 1.0f);
                state.phase += static_cast<double>(freq) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * gain;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::AudioNoise: {
                state.rng ^= state.rng << 13;
                state.rng ^= state.rng >> 17;
                state.rng ^= state.rng << 5;
                const float n = static_cast<float>(state.rng & 0xFFFF) / 32768.0f - 1.0f;
                values[index] = n * op.p0;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Filter: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                float cutoff = op.p0;
                const float cutMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                cutoff *= clamp(1.0f + cutMod, 0.05f, 8.0f);
                cutoff = clamp(cutoff, 20.0f, maxCutoff);
                const float alpha = 1.0f - std::exp(-2.0f * 3.14159265f * cutoff * dt);
                state.filter += (inputL - state.filter) * alpha;
                state.filterRight += (inputR - state.filterRight) * alpha;
                values[index] = state.filter;
                valuesRight[index] = state.filterRight;
                break;
            }
            case AudioOpKind::Gain: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                values[index] = inputL * gain;
                valuesRight[index] = inputR * gain;
                break;
            }
            case AudioOpKind::AudioOutput: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inputL;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float panMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                const float pan = clamp(op.p1 + panMod, -1.0f, 1.0f);
                const float valueL = inputL * gain;
                const float valueR = inputR * gain;
                mix.left += valueL * (pan > 0.0f ? 1.0f - pan : 1.0f);
                mix.right += valueR * (pan < 0.0f ? 1.0f + pan : 1.0f);
                values[index] = valueL;
                valuesRight[index] = valueR;
                break;
            }
            }

            const float absPeak = std::max(std::fabs(values[index]), std::fabs(valuesRight[index]));
            if (absPeak > blockPeaks[index]) blockPeaks[index] = absPeak;
        }

        const float outL = std::clamp(mix.left, -1.0f, 1.0f);
        const float outR = std::clamp(mix.right, -1.0f, 1.0f);
        left[i] = outL;
        right[i] = outR;
        const float mAbs = std::max(std::fabs(outL), std::fabs(outR));
        if (mAbs > masterPeak) masterPeak = mAbs;
        masterSumSq += 0.5 * (static_cast<double>(outL) * outL + static_cast<double>(outR) * outR);

        time += rate * invSampleRate;
        curBeat += beatStep;
    }

    // Publish lock-free telemetry snapshot once per 1024-sample block (~47 Hz) for zero-cost
    // visual reactivity on the OBS video thread.
    if (telemetry) {
        const size_t stride =
            std::max<size_t>(1, left.size() / LiveAudioTelemetry::kWaveSamples);
        for (size_t w = 0; w < LiveAudioTelemetry::kWaveSamples; ++w) {
            const size_t si = std::min(w * stride, left.size() - 1);
            telemetry->waveLeft[w].store(left[si], std::memory_order_relaxed);
            telemetry->waveRight[w].store(right[si], std::memory_order_relaxed);
        }
        const float rms = left.empty()
                              ? 0.0f
                              : static_cast<float>(std::sqrt(masterSumSq / left.size()));
        telemetry->masterPeak.store(masterPeak, std::memory_order_relaxed);
        telemetry->masterRms.store(rms, std::memory_order_relaxed);

        for (const PreparedAudioOp& op : plan.ops) {
            const size_t idx = op.index;
            if (idx >= LiveAudioTelemetry::kMaxNodes) continue;
            AudioNodeState& st = states[idx];
            st.visualPulse = std::max(blockPeaks[idx], st.visualPulse * 0.85f);
            float modVal = st.visualPulse;
            switch (op.kind) {
            case AudioOpKind::Lfo:
            case AudioOpKind::Envelope:
            case AudioOpKind::AudioAnalyze:
                modVal = values[idx];
                break;
            case AudioOpKind::Sequencer:
            case AudioOpKind::DrumSequencer:
            case AudioOpKind::EuclideanSequencer:
            case AudioOpKind::M185Sequencer:
                modVal = std::clamp(std::max(st.seqModOut, st.visualPulse), 0.0f, 1.0f);
                break;
            case AudioOpKind::Bassline:
                modVal = st.bassline ? st.bassline->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Synth:
                modVal = st.polySynth ? st.polySynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::DrumSynth:
                modVal = st.drumSynth ? st.drumSynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::DrumPlayer:
                modVal = st.drumPlayer ? st.drumPlayer->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::KarplusStrong:
                modVal = st.karplusStrong ? st.karplusStrong->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::ModelD:
                modVal = st.modelDSynth ? st.modelDSynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Granulator:
                modVal = st.granulator ? st.granulator->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Stutter:
                modVal = st.stutter ? std::max(st.stutter->lastEnvelope(), st.visualPulse)
                                    : st.visualPulse;
                break;
            case AudioOpKind::Pumper:
                modVal = st.pumper ? st.pumper->evaluateAtBeat(endBeat) : st.visualPulse;
                break;
            case AudioOpKind::Metallic:
                modVal = st.metallic ? st.metallic->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Wavetable:
                modVal = st.wavetable ? st.wavetable->lastEnvelope() : st.visualPulse;
                break;
            default:
                modVal = std::clamp(st.visualPulse, 0.0f, 1.0f);
                break;
            }
            telemetry->nodeMod[idx].store(modVal, std::memory_order_relaxed);
        }
        telemetry->version.store(graphVersion, std::memory_order_relaxed);
    }
}

// --- OBS source -----------------------------------------------------------

struct NodeGraphSource {
    obs_source_t* source = nullptr;

    std::mutex graphMutex;
    std::shared_ptr<const CompiledGraph> compiled;
    std::string graphText;
    std::atomic<int> width{kDefaultWidth};
    std::atomic<int> height{kDefaultHeight};
    std::atomic<double> bpm{120.0};
    std::atomic<double> rate{1.0};
    std::atomic<bool> playing{true};

    std::atomic<double> videoTime{0.0};
    std::atomic<double> audioTime{0.0};
    std::atomic<bool> audioClockValid{false};
    std::atomic<int64_t> audioLastNs{0};
    std::atomic<bool> resetAudioStates{false};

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

    uint64_t audioGraphVersion = 0;
    std::vector<AudioNodeState> audioStates;
    PreparedAudioPlan audioPlan;
    LiveAudioTelemetry audioTelemetry;
    std::thread audioThread;
    std::atomic<bool> audioQuit{false};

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

void compileAndStore(NodeGraphSource* data, const std::string& text, bool force = false) {
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (!force && !text.empty() && text == data->graphText) return;
        data->graphText = text;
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
        data->compiled = std::move(compiled);
        data->graphVersion.fetch_add(1);
    }
    data->hasAudioOrMidi.store(hasAudioOrMidi);
    if (!hasAudioOrMidi) data->audioClockValid.store(false);
    data->staticVisual.store(core::nodeGraphIsStatic(graph));
    data->frameDirty.store(true);
    data->textureDirty.store(true);
    data->loggedError.store(0);
}

void applySettings(NodeGraphSource* data, obs_data_t* settings) {
    const char* graph = obs_data_get_string(settings, "graph");
    compileAndStore(data, graph ? graph : std::string());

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
    data->audioThread = std::thread(audioThreadMain, data);
    return data;
}

void nodeDestroy(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->audioQuit.store(true);
    if (data->audioThread.joinable()) data->audioThread.join();
    if (data->texture) gs_texture_destroy(data->texture);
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
        time = data->audioTime.load();
        data->videoTime.store(time);
    } else {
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
            const double beat = time * data->bpm.load() / 60.0;
            const int64_t nowNs = static_cast<int64_t>(os_gettime_ns());
            const int64_t lastAudioNs = data->audioLastNs.load(std::memory_order_relaxed);
            const bool telemetryActive =
                data->audioClockValid.load(std::memory_order_relaxed) && lastAudioNs > 0 &&
                (nowNs - lastAudioNs) < 200000000ll;

            ClipVectorTransform clipXform;
            clipXform.posXNorm = data->clipPosXNorm.load(std::memory_order_relaxed);
            clipXform.posYNorm = data->clipPosYNorm.load(std::memory_order_relaxed);
            clipXform.scaleX = data->clipScaleX.load(std::memory_order_relaxed);
            clipXform.scaleY = data->clipScaleY.load(std::memory_order_relaxed);
            clipXform.rotationDeg = data->clipRotationDeg.load(std::memory_order_relaxed);
            clipXform.anchorX = data->clipAnchorX.load(std::memory_order_relaxed);
            clipXform.anchorY = data->clipAnchorY.load(std::memory_order_relaxed);

            const QImage& frameRef =
                renderVisual(*compiled, version, time, beat, targetW, targetH, data->noiseTile,
                             data->visualPool, clipXform, &data->audioTelemetry, telemetryActive);
            data->lastFramePtr = &frameRef;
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

/// Node audio is pushed as a normal OBS audio stream rather than through audio_render: this
/// is the path OBS monitoring (and therefore what the user hears) consumes. The thread
/// renders one block per 512 frames and paces itself in real time, sleeping at 0% CPU
/// whenever the clip has no audio/MIDI outputs or is disconnected from all active scenes.
void audioThreadMain(NodeGraphSource* data) {
    constexpr double kSampleRate = 48000.0;
    std::vector<float> left(kNodeGraphAudioBlockFrames, 0.0f);
    std::vector<float> right(kNodeGraphAudioBlockFrames, 0.0f);
    auto next = std::chrono::steady_clock::now();
    uint64_t timestamp = os_gettime_ns();
    static const bool logAudio = std::getenv("RONA_NODES_AUDIO_LOG") != nullptr;

    while (!data->audioQuit.load(std::memory_order_relaxed)) {
        const bool sourceLive = !data->source || obs_source_showing(data->source) ||
                                obs_source_active(data->source);
        if (!data->hasAudioOrMidi.load(std::memory_order_relaxed) || !sourceLive) {
            data->audioClockValid.store(false, std::memory_order_relaxed);
            timestamp += static_cast<uint64_t>(kNodeGraphAudioBlockFrames) * 1000000000ull /
                         static_cast<uint64_t>(kSampleRate);
            next += std::chrono::microseconds(static_cast<long long>(kNodeGraphAudioBlockFrames) *
                                              1000000ll / static_cast<long long>(kSampleRate));
            const auto now = std::chrono::steady_clock::now();
            if (next < now - std::chrono::milliseconds(200)) next = now;
            std::this_thread::sleep_until(next);
            continue;
        }
        std::shared_ptr<const CompiledGraph> compiled;
        uint64_t version = 0;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            compiled = data->compiled;
            version = data->graphVersion.load(std::memory_order_relaxed);
        }

        if (data->resetAudioStates.exchange(false)) {
            data->audioStates.clear();
            if (compiled) data->audioStates.resize(compiled->graph.nodes.size());
            data->audioPlan.version = 0;
            data->audioClockValid.store(false);
        }

        const bool playing = data->playing.load() && data->rate.load() > 0.0;
        bool produced = false;
        if (compiled) {
            if (version != data->audioGraphVersion) {
                data->audioGraphVersion = version;
                data->audioStates.resize(compiled->graph.nodes.size());
            }
            if (data->audioStates.size() != compiled->graph.nodes.size())
                data->audioStates.resize(compiled->graph.nodes.size());

            if (playing) {
                std::shared_ptr<const core::MidiClipData> clipMidiSnap;
                {
                    std::lock_guard<std::mutex> lock(data->clipMidiMutex);
                    clipMidiSnap = data->clipMidi;
                }
                double time = data->audioTime.load();
                if (!data->audioClockValid.load()) time = data->videoTime.load();
                renderAudioBlock(*compiled, version, data->audioStates, data->audioPlan, time,
                                 data->bpm.load(), data->rate.load(),
                                 static_cast<size_t>(kSampleRate), left, right,
                                 &data->audioTelemetry, clipMidiSnap.get());
                data->audioTime.store(time + static_cast<double>(kNodeGraphAudioBlockFrames) *
                                                 data->rate.load() / kSampleRate);
                produced = true;
            }
        }

        if (!produced) {
            std::fill(left.begin(), left.end(), 0.0f);
            std::fill(right.begin(), right.end(), 0.0f);
        }

        if (logAudio) {
            static std::atomic<int> blocks{0};
            const int block = blocks.fetch_add(1);
            if (block % 48 == 0) {
                float peak = 0.0f;
                double sum = 0.0;
                int crossings = 0;
                float previous = 0.0f;
                for (float sample : left) {
                    peak = std::max(peak, std::fabs(sample));
                    sum += static_cast<double>(sample) * sample;
                    if ((previous < 0.0f && sample >= 0.0f) ||
                        (previous > 0.0f && sample <= 0.0f))
                        ++crossings;
                    previous = sample;
                }
                const double rms = std::sqrt(sum / static_cast<double>(left.size()));
                const double hz = static_cast<double>(crossings) * kSampleRate /
                                  (2.0 * static_cast<double>(left.size()));
                std::fprintf(stderr,
                             "rona-nodes audio block=%d peak=%.3f rms=%.3f hz~%.1f\n", block,
                             peak, rms, hz);
            }
        }

        pushAudioBlock(data, left.data(), right.data(), timestamp);
        if (produced) {
            data->audioClockValid.store(true);
            data->audioLastNs.store(static_cast<int64_t>(os_gettime_ns()));
        }

        timestamp += static_cast<uint64_t>(kNodeGraphAudioBlockFrames) * 1000000000ull /
                     static_cast<uint64_t>(kSampleRate);
        next += std::chrono::microseconds(static_cast<long long>(kNodeGraphAudioBlockFrames) *
                                          1000000ll / static_cast<long long>(kSampleRate));
        const auto now = std::chrono::steady_clock::now();
        if (next < now - std::chrono::milliseconds(200)) next = now;
        std::this_thread::sleep_until(next);
    }
}

void nodeRestart(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->videoTime.store(0.0);
    data->audioTime.store(0.0);
    data->audioClockValid.store(false);
    data->audioLastNs.store(0);
    data->resetAudioStates.store(true);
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
    data->audioClockValid.store(false);
    data->resetAudioStates.store(true);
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
    data->audioClockValid.store(false);
    data->resetAudioStates.store(true);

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

    struct PreviewPool {
        VisualRenderPool pool;
        QImage noiseTile = makeNoiseTile(0x51ED270Bu);
    };
    static PreviewPool preview;
    static std::mutex previewMutex;
    std::lock_guard<std::mutex> lock(previewMutex);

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
    data->clipMidi = std::make_shared<core::MidiClipData>(midiClip);
}

} // namespace rona::render
#else
namespace rona::render {
void registerNodeGraphSource() {}
bool renderNodeGraphPreview(const core::CompiledGraph&, uint64_t, double, double, int, int,
                            QImage&, std::unordered_map<uint32_t, QImage>&) {
    return false;
}
void setNodeGraphClipTransform(void*, float, float, float, float, float, float, float) {}
void setNodeGraphClipMidi(void*, const core::MidiClipData&) {}
} // namespace rona::render
#endif

