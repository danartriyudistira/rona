#include "nodes/modules/visual/source/sticker_cutout.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QPainter>
#include <QPen>
#include <QTransform>

namespace rona::visual {

namespace {

/// Deterministic xorshift PRNG so "random" layouts stay stable for a given seed.
struct StickerRng {
    uint32_t state;
    explicit StickerRng(double seed)
        : state(static_cast<uint32_t>(seed * 7.0 + 13.0)) {
        if (state == 0) state = 0x9E3779B9u;
    }
    uint32_t next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    double unit() { return static_cast<double>(next() & 0x7FFFFF) / 8388608.0; }
};

QBrush stickerBrush(const QImage& texture, const QColor& solid, double w, double h) {
    if (!texture.isNull() && texture.width() > 0 && texture.height() > 0) {
        const QImage tex = texture.format() == QImage::Format_ARGB32_Premultiplied
                               ? texture
                               : texture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QBrush brush(tex);
        brush.setTransform(QTransform::fromScale(w / tex.width(), h / tex.height()));
        return brush;
    }
    return QBrush(solid);
}

/// One die-cut sticker: a coloured/textured border with an inset artwork fill.
void drawSticker(QPainter& painter, double x, double y, double size,
                 const StickerCutoutStyle& s) {
    const double sw = std::max(4.0, size);
    const double sh = sw; // stickers are square
    const QRectF outer(x, y, sw, sh);
    const double border = std::clamp(sw * 0.12, 1.5, 14.0);
    const double radius = std::clamp(sw * 0.16, 2.0, 26.0);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Die-cut edge (colour B / texture B).
    painter.setPen(Qt::NoPen);
    painter.setBrush(stickerBrush(s.textureB, s.colorB, sw, sh));
    painter.drawRoundedRect(outer, radius, radius);

    // Artwork / fill (colour A / texture A), inset inside the border.
    const QRectF inner = outer.adjusted(border, border, -border, -border);
    painter.setBrush(stickerBrush(s.textureA, s.colorA, inner.width(), inner.height()));
    painter.drawRoundedRect(inner, radius * 0.55, radius * 0.55);

    // Crisp ink outline around the cut edge.
    if (s.ink.isValid()) {
        QPen inkPen(s.ink);
        inkPen.setWidthF(std::max(1.0, sw * 0.02));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(inkPen);
        painter.drawRoundedRect(outer.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }

    painter.restore();
}

} // namespace

void paintStickerCutout(QPainter& painter, int width, int height, double /*time*/,
                        const StickerCutoutStyle& s) {
    if (width <= 0 || height <= 0) return;
    painter.setRenderHint(QPainter::Antialiasing, true);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double gap = std::max(0.0, s.spacing);
    const double sz = std::max(4.0, s.size);
    const double pitch = sz + gap;

    StickerRng rng(s.seed);
    const double variation = std::clamp(s.variation, 0.0, 80.0) / 100.0;
    auto variedSize = [&](double base) {
        if (variation <= 0.0001) return base;
        const double factor = 1.0 + variation * (rng.unit() * 2.0 - 1.0);
        return std::clamp(base * factor, base * 0.45, base * 1.6);
    };

    if (s.mode == QStringLiteral("random")) {
        const double area = w * h;
        const int count = std::clamp(
            static_cast<int>(area / std::max(1.0, pitch * pitch) * 0.55), 1, 400);
        for (int i = 0; i < count; ++i) {
            const double drawSize = variedSize(sz);
            const double x = rng.unit() * std::max(1.0, w - drawSize);
            const double y = rng.unit() * std::max(1.0, h - drawSize);
            drawSticker(painter, x, y, drawSize, s);
        }
        return;
    }

    // "grid" and "aligned" both use a centred regular grid; aligned staggers odd rows.
    const int cols = std::max(1, static_cast<int>(std::ceil((w + gap) / pitch)));
    const int rows = std::max(1, static_cast<int>(std::ceil((h + gap) / pitch)));
    const double totalW = cols * sz + (cols - 1) * gap;
    const double totalH = rows * sz + (rows - 1) * gap;
    const double originX = (w - totalW) * 0.5;
    const double originY = (h - totalH) * 0.5;
    const bool stagger = (s.mode == QStringLiteral("aligned"));

    for (int row = 0; row < rows; ++row) {
        const double rowShift = (stagger && (row & 1)) ? pitch * 0.5 : 0.0;
        for (int col = 0; col < cols; ++col) {
            const double cellX = originX + col * pitch + rowShift;
            const double cellY = originY + row * pitch;
            const double drawSize = variedSize(sz);
            // Keep varied stickers centred within their nominal cell.
            drawSticker(painter, cellX + (sz - drawSize) * 0.5,
                        cellY + (sz - drawSize) * 0.5, drawSize, s);
        }
    }
}

} // namespace rona::visual
