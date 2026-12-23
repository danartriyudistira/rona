#include "rona/domain/platform_sources.h"
#include "nodes/modules/visual/source/typography.h"

#include <QFont>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace rona::render {
namespace {

constexpr float kPi = 3.14159265358979f;

uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x != 0 ? x : 0x9E3779B9u;
}

float rand01(uint32_t seed) {
    const uint32_t mixed = hash32(seed + 0x9E3779B9u);
    return static_cast<float>(mixed >> 8) * (1.0f / 16777216.0f);
}

float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

QFont makeFont(const TypographySettings& settings, float pixelSize) {
    QFont font(QString::fromStdString(
        rona::platform_sources::platformFontFamily(settings.font.toStdString())));
    font.setPixelSize(std::max(1, static_cast<int>(std::lround(pixelSize))));
    font.setWeight(static_cast<QFont::Weight>(
        std::clamp(static_cast<int>(std::lround(settings.weight)), 1, 1000)));
    font.setKerning(true);
    return font;
}

struct Glyph {
    QPainterPath path;
    QPointF origin;
    int index = 0;
};

struct Layout {
    std::vector<Glyph> glyphs;
    float width = 0.0f;
    float height = 0.0f;
    float ascent = 0.0f;
    float lineHeight = 0.0f;
};

/// Shapes every line once and keeps the per-glyph paths. Animation only moves these
/// paths, so a static text costs a handful of fills per frame.
Layout buildLayout(const TypographySettings& settings, const QFont& font) {
    Layout out;
    const QFontMetricsF metrics(font);
    out.ascent = static_cast<float>(metrics.ascent());
    out.lineHeight = std::max(1.0f, static_cast<float>(metrics.height()) *
                                       std::max(0.4f, settings.leading));
    const float em = static_cast<float>(font.pixelSize());
    const float tracking = settings.tracking / 1000.0f * em;

    const QStringList lines = settings.text.split(QLatin1Char('\n'));
    std::vector<float> lineWidths;
    lineWidths.reserve(static_cast<size_t>(lines.size()));
    int glyphIndex = 0;
    for (int lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const QString& text = lines[lineIndex];
        QTextLayout layout(text, font);
        layout.setCacheEnabled(true);
        QTextOption option;
        option.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(option);
        layout.beginLayout();
        QTextLine line = layout.createLine();
        if (!line.isValid()) {
            lineWidths.push_back(0.0f);
            continue;
        }
        line.setPosition(QPointF(0.0, lineIndex * out.lineHeight));
        layout.endLayout();

        const float baseline = lineIndex * out.lineHeight + out.ascent;
        float shift = 0.0f;
        int glyphsInLine = 0;
        for (const QGlyphRun& run : line.glyphRuns()) {
            const QRawFont raw = run.rawFont();
            const QList<quint32> indexes = run.glyphIndexes();
            const QList<QPointF> positions = run.positions();
            for (int k = 0; k < indexes.size() && k < positions.size(); ++k) {
                Glyph glyph;
                glyph.path = raw.pathForGlyph(indexes[k]);
                glyph.origin = QPointF(positions[k].x() + shift, baseline);
                glyph.index = glyphIndex++;
                out.glyphs.push_back(std::move(glyph));
                shift += tracking;
                ++glyphsInLine;
            }
        }
        const float natural = static_cast<float>(line.naturalTextWidth());
        lineWidths.push_back(std::max(0.0f, natural + std::max(0, glyphsInLine - 1) * tracking));
    }

    for (float width : lineWidths) out.width = std::max(out.width, width);
    out.height = std::max(out.lineHeight, out.lineHeight * lines.size());

    // Align each line inside the block. The block itself is centred in the frame.
    size_t cursor = 0;
    for (int lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const float lineWidth = lineWidths[static_cast<size_t>(lineIndex)];
        float offset = 0.0f;
        if (settings.align == 1) offset = (out.width - lineWidth) * 0.5f;
        else if (settings.align == 2) offset = out.width - lineWidth;
        for (size_t i = cursor; i < out.glyphs.size(); ++i) {
            const float y = out.glyphs[i].origin.y();
            const int glyphLine = static_cast<int>(
                std::lround((y - out.ascent) / std::max(1.0f, out.lineHeight)));
            if (glyphLine != lineIndex) break;
            out.glyphs[i].origin.rx() += offset;
            cursor = i + 1;
        }
    }
    return out;
}

std::shared_ptr<const Layout> cachedLayout(const TypographySettings& settings, const QFont& font,
                                           int pixelSize) {
    static std::mutex sCacheMutex;
    static std::unordered_map<std::string, std::shared_ptr<const Layout>> cache;
    const std::string key =
        settings.text.toStdString() + "|" + settings.font.toStdString() + "|" +
        std::to_string(pixelSize) + "|" + std::to_string(int(settings.weight)) + "|" +
        std::to_string(int(settings.tracking * 10)) + "|" +
        std::to_string(int(settings.leading * 100)) + "|" + std::to_string(settings.align);
    {
        std::lock_guard<std::mutex> lock(sCacheMutex);
        const auto it = cache.find(key);
        if (it != cache.end()) return it->second;
    }
    auto built = std::make_shared<Layout>(buildLayout(settings, font));
    {
        std::lock_guard<std::mutex> lock(sCacheMutex);
        if (cache.size() > 16) cache.clear();
        cache[key] = built;
    }
    return built;
}

struct MotionState {
    float dx = 0.0f;
    float dy = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotation = 0.0f;
    float alpha = 1.0f;
};

MotionState motionFor(int index, int count, const TypographySettings& settings, double t,
                      float em) {
    MotionState m;
    const float amount = settings.amount / 100.0f;
    switch (settings.motion) {
        case 1: {  // stagger: letters rise in sequence, then the word clears and repeats
            const double cycle = t * 0.45 - std::floor(t * 0.45);
            const double delay =
                (count > 1 ? static_cast<double>(index) / (count - 1) : 0.0) * 0.55 *
                static_cast<double>(settings.stagger);
            const float p = static_cast<float>(std::clamp((cycle - delay) / 0.22, 0.0, 1.0));
            const float eased = smoothstep(p);
            m.alpha = eased;
            if (cycle > 0.88)
                m.alpha *= static_cast<float>(std::clamp((1.0 - cycle) / 0.12, 0.0, 1.0));
            m.dy = (1.0f - eased) * em * 0.5f * amount;
            break;
        }
        case 2: {  // typewriter: one glyph at a time, then retype
            const double cycle = t * 0.5 - std::floor(t * 0.5);
            const int shown = static_cast<int>(cycle * (count + 3));
            if (index >= shown) m.alpha = 0.0f;
            break;
        }
        case 3: {  // wave
            const float phase = static_cast<float>(t * 2.0 * kPi) + index * 0.55f;
            m.dy = std::sin(phase) * em * 0.3f * amount;
            m.rotation = std::cos(phase) * 5.0f * amount;
            break;
        }
        case 4: {  // jitter, deterministic per glyph so it does not shimmer randomly
            const uint32_t step = static_cast<uint32_t>(t * 12.0);
            const float rx = rand01(hash32(static_cast<uint32_t>(index) * 2654435761u + step));
            const float ry = rand01(hash32(static_cast<uint32_t>(index) * 40503u + step * 977u));
            m.dx = (rx - 0.5f) * em * 0.35f * amount;
            m.dy = (ry - 0.5f) * em * 0.35f * amount;
            m.rotation = (rx - 0.5f) * 14.0f * amount;
            break;
        }
        case 5:  // marquee: handled at the block level
            break;
        case 6: {  // flip: each letter turns around its baseline in sequence
            const float phase = static_cast<float>(t * 2.0 * kPi) + index * 0.5f;
            const float c = std::cos(phase);
            m.scaleY = std::max(0.06f, std::abs(c));
            m.alpha = c >= 0.0f ? 1.0f : 0.55f;
            m.dy = (1.0f - m.scaleY) * em * 0.15f;
            break;
        }
        case 7: {  // orbit
            const float angle = static_cast<float>(t * 2.0 * kPi * 0.6) + index * 0.55f;
            m.dx = std::cos(angle) * em * 0.35f * amount;
            m.dy = std::sin(angle) * em * 0.35f * amount;
            break;
        }
        default:
            break;
    }
    return m;
}

} // namespace

QImage renderTypography(const TypographySettings& settings, double time, double beat,
                        int width, int height, QImage* reuseTarget) {
    width = std::clamp(width, 16, 4096);
    height = std::clamp(height, 16, 4096);
    QImage localFrame;
    QImage& frame = reuseTarget ? *reuseTarget : localFrame;
    if (frame.isNull() || frame.width() != width || frame.height() != height ||
        frame.format() != QImage::Format_ARGB32_Premultiplied || !frame.isDetached()) {
        frame = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    std::memset(frame.bits(), 0, static_cast<size_t>(frame.sizeInBytes()));
    if (settings.text.isEmpty()) return frame;

    const float scale = static_cast<float>(height) / 720.0f;
    const float em = std::clamp(settings.size * scale, 4.0f, static_cast<float>(height) * 2.0f);
    const QFont font = makeFont(settings, em);
    const std::shared_ptr<const Layout> layoutPtr = cachedLayout(settings, font, font.pixelSize());
    const Layout& layout = *layoutPtr;
    if (layout.glyphs.empty()) return frame;

    QPainter painter(&frame);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const double t = settings.bpmSync ? beat * 0.25 * settings.speed
                                      : time * static_cast<double>(settings.speed);
    const int count = static_cast<int>(layout.glyphs.size());
    const bool marquee = settings.motion == 5;

    const float blockX = marquee ? 0.0f : (width - layout.width) * 0.5f;
    const float blockY = (height - layout.height) * 0.5f;
    const QColor fill = settings.fill;
    const float marqueeSpan = layout.width + em * 0.6f;
    float marqueeStart = 0.0f;
    int copies = 1;
    if (marquee) {
        const double cycle = t * 0.25 - std::floor(t * 0.25);
        marqueeStart = -static_cast<float>(cycle) * marqueeSpan;
        copies = std::max(1, static_cast<int>(std::ceil(width / marqueeSpan)) + 1);
    }

    float lastAlpha = 1.0f;
    for (int copy = 0; copy < copies; ++copy) {
        const float baseX = marquee ? marqueeStart + copy * marqueeSpan : blockX;
        for (const Glyph& glyph : layout.glyphs) {
            const MotionState motion = motionFor(glyph.index, count, settings, t, em);
            if (motion.alpha <= 0.02f) continue;
            if (std::fabs(motion.alpha - lastAlpha) > 1e-4f) {
                painter.setOpacity(motion.alpha);
                lastAlpha = motion.alpha;
            }
            painter.resetTransform();
            painter.translate(baseX + glyph.origin.x() + motion.dx,
                              blockY + glyph.origin.y() + motion.dy);
            if (motion.rotation != 0.0f) painter.rotate(motion.rotation);
            if (motion.scaleX != 1.0f || motion.scaleY != 1.0f)
                painter.scale(motion.scaleX, motion.scaleY);
            painter.fillPath(glyph.path, fill);
        }
    }
    painter.resetTransform();

    if (settings.motion == 2) {
        // Typewriter caret follows the last revealed glyph.
        const double cycle = t * 0.5 - std::floor(t * 0.5);
        const int shown = static_cast<int>(cycle * (count + 3));
        const Glyph& anchor = layout.glyphs[static_cast<size_t>(
            std::clamp(shown, 0, count - 1))];
        const QRectF caret(blockX + anchor.origin.x() + em * 0.04f,
                           blockY + anchor.origin.y() - layout.ascent,
                           std::max(2.0f, em * 0.06f), layout.lineHeight * 0.9f);
        painter.setOpacity(0.85);
        painter.fillRect(caret, fill);
    }

    painter.end();
    return frame;
}

} // namespace rona::render
