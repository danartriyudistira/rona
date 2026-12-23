#include "rona/domain/platform_sources.h"
#include "nodes/modules/visual/source/particle_morph.h"

#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRadialGradient>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <unordered_map>
#include <vector>

namespace rona::render {
namespace {

constexpr float kPi = 3.14159265358979f;

float clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }
float mix(float a, float b, float t) { return a + (b - a) * t; }

uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x != 0 ? x : 0x9E3779B9u;
}

// --- pixel canvas ---------------------------------------------------------

/// Minimal premultiplied-ARGB canvas. Grains are stamped straight into the frame
/// buffer: thousands of soft discs per frame are far cheaper this way than one
/// QPainter call per particle. The inner loops keep their own row pointers so no
/// per-pixel QImage call is needed.
struct Canvas {
    uchar* bits = nullptr;
    int bytesPerLine = 0;
    int width = 0;
    int height = 0;

    inline void blendFixed(QRgb* row, int x, int a256, int ir, int ig, int ib) const {
        if (a256 <= 0) return;
        const QRgb dst = row[x];
        const int keep = 256 - a256;
        const int nr = std::min<int>(255, (ir * a256 + static_cast<int>((dst >> 16) & 0xFF) * keep) >> 8);
        const int ng = std::min<int>(255, (ig * a256 + static_cast<int>((dst >> 8) & 0xFF) * keep) >> 8);
        const int nb = std::min<int>(255, (ib * a256 + static_cast<int>(dst & 0xFF) * keep) >> 8);
        const int na = std::min<int>(255, (255 * a256 + static_cast<int>((dst >> 24) & 0xFF) * keep) >> 8);
        row[x] = qRgba(nr, ng, nb, na);
    }

    void dot(float cx, float cy, float radius, float r, float g, float b, float alpha) {
        if (radius <= 0.0f || alpha <= 0.0f) return;
        const int ir = std::clamp(static_cast<int>(r * 255.0f + 0.5f), 0, 255);
        const int ig = std::clamp(static_cast<int>(g * 255.0f + 0.5f), 0, 255);
        const int ib = std::clamp(static_cast<int>(b * 255.0f + 0.5f), 0, 255);
        const float alpha256 = alpha * 256.0f;
        const float outer = radius + 0.5f;
        const float outer2 = outer * outer;
        const float inner2 = (radius - 0.5f) * (radius - 0.5f);
        const float invFeather = 1.0f / std::max(1e-3f, outer2 - inner2);
        const float reach = outer + 0.5f;
        const int x0 = std::max(0, static_cast<int>(std::floor(cx - reach)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(cx + reach)));
        const int y0 = std::max(0, static_cast<int>(std::floor(cy - reach)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(cy + reach)));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(bits + static_cast<size_t>(y) * bytesPerLine);
            const float dy = (y + 0.5f) - cy;
            const float dy2 = dy * dy;
            for (int x = x0; x <= x1; ++x) {
                const float dx = (x + 0.5f) - cx;
                const float distance2 = dx * dx + dy2;
                if (distance2 > outer2) continue;
                // One-pixel soft edge, measured in squared distance so no sqrt is needed.
                const float coverage = std::clamp((outer2 - distance2) * invFeather, 0.0f, 1.0f);
                const int a256 = static_cast<int>(alpha256 * coverage);
                if (a256 > 0) blendFixed(row, x, a256, ir, ig, ib);
            }
        }
    }

    void line(float x0, float y0, float x1, float y1, float thickness, float r, float g,
              float b, float alpha) {
        const int ir = std::clamp(static_cast<int>(r * 255.0f + 0.5f), 0, 255);
        const int ig = std::clamp(static_cast<int>(g * 255.0f + 0.5f), 0, 255);
        const int ib = std::clamp(static_cast<int>(b * 255.0f + 0.5f), 0, 255);
        const float alpha256 = alpha * 256.0f;
        const float half = std::max(0.35f, thickness * 0.5f);
        const float reach = half + 0.75f;
        const int bx0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - reach)));
        const int bx1 =
            std::min(width - 1, static_cast<int>(std::ceil(std::max(x0, x1) + reach)));
        const int by0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - reach)));
        const int by1 =
            std::min(height - 1, static_cast<int>(std::ceil(std::max(y0, y1) + reach)));
        const float vx = x1 - x0;
        const float vy = y1 - y0;
        const float length2 = vx * vx + vy * vy;
        const float invLength2 = length2 > 1e-6f ? (1.0f / length2) : 0.0f;
        const float outer = half + 0.5f;
        const float outer2 = outer * outer;
        const float inner2 = std::max(0.0f, (half - 0.5f) * (half - 0.5f));
        const float invFeather = 1.0f / std::max(1e-3f, outer2 - inner2);
        for (int y = by0; y <= by1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(bits + static_cast<size_t>(y) * bytesPerLine);
            const float py = (y + 0.5f) - y0;
            for (int x = bx0; x <= bx1; ++x) {
                const float px = (x + 0.5f) - x0;
                const float t = clamp01((px * vx + py * vy) * invLength2);
                const float dx = px - vx * t;
                const float dy = py - vy * t;
                const float distance2 = dx * dx + dy * dy;
                if (distance2 > outer2) continue;
                const float coverage = std::clamp((outer2 - distance2) * invFeather, 0.0f, 1.0f);
                const int a256 = static_cast<int>(alpha256 * coverage);
                if (a256 > 0) blendFixed(row, x, a256, ir, ig, ib);
            }
        }
    }

    /// A grain drawn as a flat quad oriented along the blow angle (precomputed cos/sin).
    void plane(float cx, float cy, float ca, float sa, float halfLength, float halfWidth, float r,
               float g, float b, float alpha) {
        if (halfLength <= 0.0f || halfWidth <= 0.0f || alpha <= 0.0f) return;
        const int ir = std::clamp(static_cast<int>(r * 255.0f + 0.5f), 0, 255);
        const int ig = std::clamp(static_cast<int>(g * 255.0f + 0.5f), 0, 255);
        const int ib = std::clamp(static_cast<int>(b * 255.0f + 0.5f), 0, 255);
        const float alpha256 = alpha * 256.0f;
        // Tight axis-aligned bounds of the rotated quad; a square bbox costs several
        // times more pixels for a long, thin grain.
        const float extentX = std::abs(ca) * halfLength + std::abs(sa) * halfWidth + 0.75f;
        const float extentY = std::abs(sa) * halfLength + std::abs(ca) * halfWidth + 0.75f;
        const int x0 = std::max(0, static_cast<int>(std::floor(cx - extentX)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(cx + extentX)));
        const int y0 = std::max(0, static_cast<int>(std::floor(cy - extentY)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(cy + extentY)));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(bits + static_cast<size_t>(y) * bytesPerLine);
            const float dy = (y + 0.5f) - cy;
            for (int x = x0; x <= x1; ++x) {
                const float dx = (x + 0.5f) - cx;
                const float lx = dx * ca + dy * sa;
                const float ly = -dx * sa + dy * ca;
                const float coverage =
                    std::clamp(halfWidth + 0.5f - std::abs(ly), 0.0f, 1.0f) *
                    std::clamp(halfLength + 0.5f - std::abs(lx), 0.0f, 1.0f);
                const int a256 = static_cast<int>(alpha256 * coverage);
                if (a256 > 0) blendFixed(row, x, a256, ir, ig, ib);
            }
        }
    }
};

// --- source pictures ------------------------------------------------------

qint64 imageFingerprint(const QImage& image) {
    if (image.isNull()) return 0;
    const int w = image.width();
    const int h = image.height();
    uint64_t hash = 1469598103934665603ull;
    auto mix64 = [&hash](uint64_t v) {
        hash ^= v;
        hash *= 1099511628211ull;
    };
    mix64(static_cast<uint64_t>(w));
    mix64(static_cast<uint64_t>(h));
    const int stepY = std::max(1, h / 16);
    const int stepX = std::max(1, w / 16);
    for (int y = stepY / 2; y < h; y += stepY) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = stepX / 2; x < w; x += stepX) {
            mix64(static_cast<uint64_t>(row[x]));
        }
    }
    return static_cast<qint64>(hash);
}

QImage prepare(const QImage& source, int width, int height) {
    if (source.isNull()) return QImage();
    if (source.size() == QSize(width, height) &&
        (source.format() == QImage::Format_ARGB32 ||
         source.format() == QImage::Format_ARGB32_Premultiplied)) {
        return source;
    }
    // A picture node hands over the same image every frame, so the scaled copy is cached;
    // rescaling a 900x900 photo to 1280x720 per frame would cost more than the rest of the
    // module together.
    static std::unordered_map<qint64, QImage> cache;
    const qint64 key = imageFingerprint(source) ^
                       (static_cast<qint64>(width) << 10) ^ static_cast<qint64>(height);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    QImage image = source;
    if (image.size() != QSize(width, height))
        image = image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (image.format() != QImage::Format_ARGB32 &&
        image.format() != QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_ARGB32);
    if (cache.size() > 6) cache.clear();
    cache.emplace(key, image);
    return image;
}

/// Built-in targets, so the node reads as a demo before anything is wired to it. Cached
/// because the same demo is redrawn every frame otherwise.
QImage builtinTarget(int width, int height, bool star) {
    static std::mutex sMutex;
    static std::unordered_map<qint64, QImage> cache;
    const qint64 key = (static_cast<qint64>(width) << 24) ^ (static_cast<qint64>(height) << 1) ^
                       (star ? 1 : 0);
    {
        std::lock_guard<std::mutex> lock(sMutex);
        const auto cached = cache.find(key);
        if (cached != cache.end()) return cached->second;
    }
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    const float extent = static_cast<float>(std::min(width, height)) * 0.62f;
    const QRectF box((width - extent) * 0.5, (height - extent) * 0.5, extent, extent);
    if (!star) {
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        path.addEllipse(box);
        path.addEllipse(box.center(), extent * 0.24, extent * 0.24);
        painter.drawPath(path);
    } else {
        QPolygonF polygon;
        for (int k = 0; k < 10; ++k) {
            const float radius = (k % 2 == 0) ? extent * 0.5f : extent * 0.21f;
            const float angle = -kPi * 0.5f + static_cast<float>(k) * kPi / 5.0f;
            polygon << QPointF(box.center().x() + std::cos(angle) * radius,
                               box.center().y() + std::sin(angle) * radius);
        }
        painter.drawPolygon(polygon);
    }
    painter.end();
    {
        std::lock_guard<std::mutex> lock(sMutex);
        if (cache.size() > 8) cache.clear();
        cache.emplace(key, image);
    }
    return image;
}

// --- sand points ----------------------------------------------------------

/// Opaque pixels of a picture, thinned to a coarse grid. Sampling the list instead
/// of the image removes the retry loops that made the first version slow, and makes
/// "nearest match" an actual distance search rather than a guess.
struct ShapePoints {
    std::vector<uint32_t> position;  ///< x | y << 16
    std::vector<uint32_t> color;     ///< r | g << 8 | b << 16
};

constexpr int kSampleStep = 2;
constexpr int kCellSize = 8;

ShapePoints collectPoints(const QImage& image) {
    ShapePoints points;
    if (image.isNull()) return points;
    const int width = image.width();
    const int height = image.height();
    points.position.reserve(static_cast<size_t>(width) * height / 10);
    points.color.reserve(points.position.capacity());
    for (int y = 0; y < height; y += kSampleStep) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < width; x += kSampleStep) {
            const QRgb pixel = row[x];
            if (qAlpha(pixel) < 96) continue;
            const int r = qRed(pixel);
            const int g = qGreen(pixel);
            const int b = qBlue(pixel);
            if (r + g + b < 24) continue;  // the empty backdrop
            points.position.push_back(static_cast<uint32_t>(x) |
                                      (static_cast<uint32_t>(y) << 16));
            points.color.push_back(static_cast<uint32_t>(r) |
                                   (static_cast<uint32_t>(g) << 8) |
                                   (static_cast<uint32_t>(b) << 16));
        }
    }
    return points;
}

/// Uniform grid over the second picture, used to pair every grain with the closest
/// free target point.
struct PointGrid {
    int cell = kCellSize;
    int columns = 0;
    int rows = 0;
    std::vector<int> start;
    std::vector<int> items;
};

PointGrid buildGrid(const ShapePoints& points, int width, int height) {
    PointGrid grid;
    grid.columns = (width + grid.cell - 1) / grid.cell;
    grid.rows = (height + grid.cell - 1) / grid.cell;
    const size_t cells = static_cast<size_t>(grid.columns) * grid.rows;
    grid.start.assign(cells + 1, 0);
    for (uint32_t packed : points.position) {
        const int x = static_cast<int>(packed & 0xFFFFu);
        const int y = static_cast<int>(packed >> 16);
        const size_t index = static_cast<size_t>(std::min(grid.rows - 1, y / grid.cell)) *
                                 grid.columns +
                             std::min(grid.columns - 1, x / grid.cell);
        ++grid.start[index + 1];
    }
    for (size_t i = 0; i < cells; ++i) grid.start[i + 1] += grid.start[i];
    grid.items.resize(points.position.size());
    std::vector<int> cursor(grid.start.begin(), grid.start.end() - 1);
    for (size_t i = 0; i < points.position.size(); ++i) {
        const uint32_t packed = points.position[i];
        const int x = static_cast<int>(packed & 0xFFFFu);
        const int y = static_cast<int>(packed >> 16);
        const size_t index = static_cast<size_t>(std::min(grid.rows - 1, y / grid.cell)) *
                                 grid.columns +
                             std::min(grid.columns - 1, x / grid.cell);
        grid.items[static_cast<size_t>(cursor[index]++)] = static_cast<int>(i);
    }
    return grid;
}

// --- motion ---------------------------------------------------------------

/// Asymmetric smoothstep: `kick` moves the half-way point earlier (grains leave
/// fast), `gather` moves it later (grains settle slowly). Polynomial, so the
/// per-grain cost stays low.
float easeAsym(float t, float kick, float gather) {
    t = clamp01(t);
    const float bias = std::clamp(0.5f + (gather - kick) * 0.30f, 0.2f, 0.8f);
    float u = t < bias ? 0.5f * t / bias : 0.5f + 0.5f * (t - bias) / (1.0f - bias);
    u = clamp01(u);
    return u * u * (3.0f - 2.0f * u);
}

struct Grain {
    float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
    float ar = 1.0f, ag = 1.0f, ab = 1.0f;
    float br = 1.0f, bg = 1.0f, bb = 1.0f;
    float z = 0.5f;
    float delay = 0.0f;
    float jitter = 0.0f;
    float cosJitter = 1.0f;
    float sinJitter = 0.0f;
    float magnitude = 1.0f;
    float sizeMul = 1.0f;
    float alphaMul = 1.0f;
};

struct Tracker {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    int index = 0;
};

std::vector<Grain> buildGrains(const QImage& first, const QImage& second,
                              const ParticleMorphSettings& settings, int count, int width,
                              int height) {
    ShapePoints firstPoints = collectPoints(first);
    ShapePoints secondPoints = collectPoints(second);
    // An unwired port arrives as a fully transparent frame, not a null image, so the
    // built-in targets are chosen by "no pixels", not by "no image".
    if (firstPoints.position.empty() && secondPoints.position.empty()) {
        firstPoints = collectPoints(builtinTarget(width, height, false));
        secondPoints = collectPoints(builtinTarget(width, height, true));
    }
    if (firstPoints.position.empty()) firstPoints = secondPoints;
    if (secondPoints.position.empty()) secondPoints = firstPoints;

    std::vector<Grain> grains;
    if (firstPoints.position.empty()) return grains;
    grains.reserve(static_cast<size_t>(count));

    PointGrid grid = buildGrid(secondPoints, width, height);
    std::vector<char> taken(secondPoints.position.size(), 0);
    std::vector<int> shuffle(secondPoints.position.size());
    std::iota(shuffle.begin(), shuffle.end(), 0);
    {
        uint32_t state = hash32(static_cast<uint32_t>(settings.seed) * 0x9E3779B9u + 0xA5u);
        for (size_t i = shuffle.size(); i > 1; --i) {
            state = hash32(state + 0x9E3779B9u);
            const size_t j = static_cast<size_t>(state) % i;
            std::swap(shuffle[i - 1], shuffle[j]);
        }
    }
    size_t shuffleCursor = 0;

    for (int i = 0; i < count; ++i) {
        uint32_t state = hash32(static_cast<uint32_t>(settings.seed) * 0x9E3779B9u +
                                static_cast<uint32_t>(i) * 2654435761u + 0x51u);
        auto nextRandom = [&state]() {
            state = hash32(state + 0x9E3779B9u);
            return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
        };

        const size_t startIndex =
            hash32(state + static_cast<uint32_t>(i)) % firstPoints.position.size();
        const uint32_t startPacked = firstPoints.position[startIndex];
        const uint32_t startColor = firstPoints.color[startIndex];
        const float ax = static_cast<float>(startPacked & 0xFFFFu);
        const float ay = static_cast<float>(startPacked >> 16);

        int match = -1;
        if (settings.nearest) {
            const int cellX = std::min(grid.columns - 1, static_cast<int>(ax) / grid.cell);
            const int cellY = std::min(grid.rows - 1, static_cast<int>(ay) / grid.cell);
            for (int ring = 0; ring <= 6 && match < 0; ++ring) {
                float best = 1e30f;
                for (int gy = cellY - ring; gy <= cellY + ring; ++gy) {
                    if (gy < 0 || gy >= grid.rows) continue;
                    for (int gx = cellX - ring; gx <= cellX + ring; ++gx) {
                        if (gx < 0 || gx >= grid.columns) continue;
                        if (std::max(std::abs(gx - cellX), std::abs(gy - cellY)) != ring)
                            continue;
                        const size_t cell = static_cast<size_t>(gy) * grid.columns + gx;
                        for (int k = grid.start[cell]; k < grid.start[cell + 1]; ++k) {
                            const int candidate = grid.items[static_cast<size_t>(k)];
                            if (taken[static_cast<size_t>(candidate)]) continue;
                            const uint32_t packed =
                                secondPoints.position[static_cast<size_t>(candidate)];
                            const float dx = static_cast<float>(packed & 0xFFFFu) - ax;
                            const float dy = static_cast<float>(packed >> 16) - ay;
                            const float distance2 = dx * dx + dy * dy;
                            if (distance2 < best) {
                                best = distance2;
                                match = candidate;
                            }
                        }
                    }
                }
            }
        }
        if (match < 0) match = shuffle[shuffleCursor++ % shuffle.size()];
        taken[static_cast<size_t>(match)] = 1;

        const uint32_t endPacked = secondPoints.position[static_cast<size_t>(match)];
        const uint32_t endColor = secondPoints.color[static_cast<size_t>(match)];

        Grain grain;
        grain.ax = ax;
        grain.ay = ay;
        grain.bx = static_cast<float>(endPacked & 0xFFFFu);
        grain.by = static_cast<float>(endPacked >> 16);
        grain.ar = static_cast<float>(startColor & 0xFFu) / 255.0f;
        grain.ag = static_cast<float>((startColor >> 8) & 0xFFu) / 255.0f;
        grain.ab = static_cast<float>((startColor >> 16) & 0xFFu) / 255.0f;
        grain.br = static_cast<float>(endColor & 0xFFu) / 255.0f;
        grain.bg = static_cast<float>((endColor >> 8) & 0xFFu) / 255.0f;
        grain.bb = static_cast<float>((endColor >> 16) & 0xFFu) / 255.0f;
        grain.z = nextRandom();
        grain.delay = nextRandom();
        grain.jitter = (nextRandom() - 0.5f) * 1.1f;
        grain.cosJitter = std::cos(grain.jitter);
        grain.sinJitter = std::sin(grain.jitter);
        grain.magnitude = 0.35f + nextRandom() * 1.3f;
        grain.sizeMul = 0.55f + nextRandom() * 0.9f;
        grain.alphaMul = 0.45f + nextRandom() * 0.55f;
        grains.push_back(grain);
    }
    return grains;
}

} // namespace

QImage renderParticleMorph(const ParticleMorphSettings& settings, const QImage& from,
                           const QImage& to, double time, int width, int height,
                           QImage* reuseTarget) {
    width = std::clamp(width, 16, 4096);
    height = std::clamp(height, 16, 4096);

    const bool builtin = from.isNull() && to.isNull();
    QImage first = builtin ? QImage() : prepare(from, width, height);
    QImage second = builtin ? QImage() : prepare(to, width, height);
    if (!builtin) {
        if (first.isNull()) first = second;
        else if (second.isNull()) second = first;
    }

    QImage localFrame;
    QImage& frame = reuseTarget ? *reuseTarget : localFrame;
    if (frame.isNull() || frame.width() != width || frame.height() != height ||
        frame.format() != QImage::Format_ARGB32_Premultiplied || !frame.isDetached()) {
        frame = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    const float backdrop = clamp01(settings.backdropOpacity);
    if (backdrop > 0.002f) {
        const int alpha = static_cast<int>(backdrop * 255.0f + 0.5f);
        frame.fill(qRgba(settings.backdrop.red() * alpha / 255,
                         settings.backdrop.green() * alpha / 255,
                         settings.backdrop.blue() * alpha / 255, alpha));
    } else {
        std::memset(frame.bits(), 0, static_cast<size_t>(frame.sizeInBytes()));
    }

    const float blow = clamp01(settings.blow / 100.0f);
    const float kick = clamp01(settings.kick / 100.0f);
    const float gather = clamp01(settings.gather / 100.0f);
    const float depth = clamp01(settings.depth / 100.0f);
    const float glow = clamp01(settings.glow);
    const float tintR = static_cast<float>(settings.tint.redF());
    const float tintG = static_cast<float>(settings.tint.greenF());
    const float tintB = static_cast<float>(settings.tint.blueF());

    const float angleRadians = settings.angle * kPi / 180.0f;
    const float directionX = std::cos(angleRadians);
    const float directionY = -std::sin(angleRadians);
    const float diagonal = std::sqrt(static_cast<float>(width) * width +
                                     static_cast<float>(height) * height);
    const float pixelScale = static_cast<float>(height) / 720.0f;

    const double speed = std::max(0.01f, settings.speed);
    double cycle = std::fmod(time * speed, 1.0);
    if (cycle < 0.0) cycle += 1.0;
    const float progress =
        static_cast<float>(cycle <= 0.5 ? cycle * 2.0 : (1.0 - cycle) * 2.0);

    const float spread = std::clamp(0.45f - kick * 0.22f, 0.12f, 0.5f);
    const float staggerBase = 1.0f - spread;

    const int count = std::clamp(settings.count, 200, 60000);
    // --- pick the sand ----------------------------------------------------
    // Pairing both pictures into one table is the expensive half of the module, so the
    // result is cached via `std::shared_ptr<const std::vector<Grain>>` protected by a mutex:
    // thread-safe across OBS video render + UI preview threads, with zero dangling references.
    static std::mutex sTablesMutex;
    static std::unordered_map<qint64, std::shared_ptr<const std::vector<Grain>>> tables;
    const qint64 firstKey = builtin ? 0x51ED27 : imageFingerprint(first);
    const qint64 secondKey = builtin ? 0x51ED27 : imageFingerprint(second);
    const qint64 tableKey =
        hash32(static_cast<uint32_t>(firstKey) ^ hash32(static_cast<uint32_t>(secondKey))) ^
        (static_cast<qint64>(hash32(static_cast<uint32_t>(settings.seed) * 0x9E3779B9u +
                                    static_cast<uint32_t>(count))) << 8) ^
        (static_cast<qint64>(width) << 40) ^ (static_cast<qint64>(height) << 20) ^
        (settings.nearest ? 0x11 : 0x22);

    std::shared_ptr<const std::vector<Grain>> grainsPtr;
    {
        std::lock_guard<std::mutex> lock(sTablesMutex);
        const auto cachedTable = tables.find(tableKey);
        if (cachedTable != tables.end()) grainsPtr = cachedTable->second;
    }
    if (!grainsPtr) {
        if (builtin) {
            first = builtinTarget(width, height, false);
            second = builtinTarget(width, height, true);
        }
        auto built = std::make_shared<std::vector<Grain>>(
            buildGrains(first, second, settings, count, width, height));
        std::lock_guard<std::mutex> lock(sTablesMutex);
        if (tables.size() > 8) tables.clear();
        tables[tableKey] = built;
        grainsPtr = std::move(built);
    }
    const std::vector<Grain>& grains = *grainsPtr;

    Canvas canvas{frame.bits(), static_cast<int>(frame.bytesPerLine()), width, height};
    std::vector<Tracker> trackers;
    if (settings.trackers) trackers.reserve(20);
    const int trackerStep =
        std::max(1, static_cast<int>(grains.size()) / (settings.dense ? 18 : 7));

    // --- animate and draw -------------------------------------------------
    for (size_t index = 0; index < grains.size(); ++index) {
        const Grain& grain = grains[index];
        const float t = clamp01((progress - grain.delay * spread) / staggerBase);
        const float eased = easeAsym(t, kick, gather);
        const float bow = std::sin(kPi * eased);

        // cos(angle + jitter) and -sin(angle + jitter) via angle-addition identity:
        // directionX = cos(angle), directionY = -sin(angle).
        const float cosDir = directionX * grain.cosJitter + directionY * grain.sinJitter;
        const float negSinDir = directionY * grain.cosJitter - directionX * grain.sinJitter;
        const float arc = blow * 0.26f * diagonal * grain.magnitude;
        const float parallax = (grain.z - 0.5f) * depth * 0.06f * height;

        const float x = mix(grain.ax, grain.bx, eased) + cosDir * arc * bow;
        const float y = mix(grain.ay, grain.by, eased) + negSinDir * arc * bow + parallax;

        const float alpha = grain.alphaMul;
        const float size = std::max(
            0.6f, settings.size * pixelScale * grain.sizeMul *
                      (1.0f + (grain.z - 0.5f) * depth * 1.2f));
        const float r = std::clamp(mix(grain.ar, grain.br, eased) * tintR, 0.0f, 1.0f);
        const float g = std::clamp(mix(grain.ag, grain.bg, eased) * tintG, 0.0f, 1.0f);
        const float b = std::clamp(mix(grain.ab, grain.bb, eased) * tintB, 0.0f, 1.0f);

        if (settings.hairline && bow > 0.02f && (index & 1u) == 0) {
            const float previous = easeAsym(std::max(0.0f, t - 0.05f), kick, gather);
            const float bowPrevious = std::sin(kPi * previous);
            const float previousX = mix(grain.ax, grain.bx, previous) + cosDir * arc * bowPrevious;
            const float previousY =
                mix(grain.ay, grain.by, previous) + negSinDir * arc * bowPrevious + parallax;
            const float velocity =
                std::sqrt((x - previousX) * (x - previousX) + (y - previousY) * (y - previousY));
            const float length = std::min(18.0f * pixelScale, velocity * 2.6f);
            if (length > 1.2f)
                canvas.line(x - directionX * length, y - directionY * length, x, y,
                            std::max(0.55f, size * 0.4f), r, g, b, alpha * 0.22f);
        }

        if (glow > 0.01f && (index % 8) == 0)
            canvas.dot(x, y, size * 2.2f, r, g, b, alpha * glow * 0.16f);

        if (settings.planes)
            canvas.plane(x, y, directionX, directionY, std::max(1.0f, size * 1.25f),
                         std::max(0.45f, size * 0.62f), r, g, b, alpha * 0.92f);
        else
            canvas.dot(x, y, size, r, g, b, alpha);

        if (settings.trackers && index % static_cast<size_t>(trackerStep) == 0 &&
            trackers.size() < 20)
            trackers.push_back(Tracker{x, y, grain.z, static_cast<int>(index)});
    }

    // --- analysis overlay -------------------------------------------------
    QPainter painter(&frame);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont font(QString::fromLatin1(rona::platform_sources::kDefaultMonoFont));
    font.setPixelSize(std::max(8, height / 90));
    painter.setFont(font);
    const int lineHeight = font.pixelSize() + 2;

    if (settings.trackers && !trackers.empty()) {
        const QColor ink(232, 245, 245, 200);
        const QColor inkDim(205, 228, 228, 165);
        for (const Tracker& tracker : trackers) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(ink, 1.0));
            painter.drawEllipse(QPointF(tracker.x, tracker.y), 3.0, 3.0);
            painter.drawLine(QPointF(tracker.x - 7.0, tracker.y),
                             QPointF(tracker.x - 3.5, tracker.y));
            painter.setPen(ink);
            painter.drawText(QPointF(tracker.x + 6.0, tracker.y + 3.0),
                             QStringLiteral("\u00b7%1").arg(tracker.index, 2, 10,
                                                            QLatin1Char('0')));
            painter.setPen(inkDim);
            painter.drawText(QPointF(tracker.x + 6.0, tracker.y + 3.0 + lineHeight),
                             QStringLiteral("Z=%1").arg(tracker.z, 0, 'f', 2));
        }

        if (settings.lines) {
            painter.setPen(QPen(QColor(226, 242, 242, 95), 0.8));
            for (size_t k = 0; k + 1 < trackers.size(); k += 2)
                painter.drawLine(QPointF(trackers[k].x, trackers[k].y),
                                 QPointF(trackers[k + 1].x, trackers[k + 1].y));
        }

        if (trackers.size() > 3) {
            for (int anchor = 0; anchor < 2; ++anchor) {
                const Tracker& tracker =
                    trackers[trackers.size() * static_cast<size_t>(anchor + 1) / 3];
                const QPointF tip(
                    std::clamp(tracker.x + width * 0.16f, 24.0f, width - 8.0f),
                    std::clamp(tracker.y - height * 0.20f - anchor * height * 0.12f, 16.0f,
                               height - 8.0f));
                const float radius = std::max(18.0f, height * 0.06f);
                QRadialGradient bloom(tip, radius);
                bloom.setColorAt(0.0, QColor(255, 255, 255, 110));
                bloom.setColorAt(1.0, QColor(255, 255, 255, 0));
                painter.setPen(Qt::NoPen);
                painter.setBrush(bloom);
                painter.drawEllipse(tip, radius, radius);

                painter.setPen(QPen(QColor(236, 248, 248, 120), 0.8));
                painter.drawLine(QPointF(tracker.x, tracker.y), tip);
                painter.setPen(QColor(245, 250, 250, 220));
                painter.drawText(tip + QPointF(4.0, 0.0), QStringLiteral("LAMP"));
                painter.setPen(QColor(208, 230, 230, 175));
                painter.drawText(tip + QPointF(4.0, lineHeight),
                                 QStringLiteral("X=%1 Y=%2 Z=%3")
                                     .arg(tracker.x / width, 0, 'f', 2)
                                     .arg(tracker.y / height, 0, 'f', 2)
                                     .arg(tracker.z, 0, 'f', 2));
            }
        }
    }

    if (settings.ruler) {
        const double y = height - std::max(10.0, height * 0.035);
        const double left = width * 0.06;
        const double right = width * 0.94;
        painter.setPen(QPen(QColor(226, 242, 242, 120), 0.8));
        painter.drawLine(QPointF(left, y), QPointF(right, y));
        for (int k = 0; k <= 10; ++k) {
            const double x = left + (right - left) * k / 10.0;
            painter.drawLine(QPointF(x, y - 4.0), QPointF(x, y));
            if (k % 2 == 0) painter.drawText(QPointF(x + 3.0, y - 6.0), QString::number(k * 10));
        }
    }

    painter.end();
    return frame;
}

} // namespace rona::render
