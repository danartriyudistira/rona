#include "nodes/modules/visual/source/sticker_cutout.h"

#include <algorithm>
#include <cmath>

#include <QPainter>
#include <QPainterPath>

namespace rona::visual {

/// Draw a single sticker at position (sx, sy) with the given style.
static void drawSticker(QPainter& painter, double sx, double sy,
                        const StickerCutoutStyle& s, int w, int h) {
    const double sw = std::max(1.0, s.size);
    const double sh = std::max(1.0, s.size);
    const double sx0 = std::clamp(sx, 0.0, static_cast<double>(w) - sw);
    const double sy0 = std::clamp(sy, 0.0, static_cast<double>(h) - sh);

    // Background fill for the sticker area (so the cutout reveals what's beneath).
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Sticker fill brush.
    QBrush fillBrush;
    if (s.useTextureA && !s.textureA.isNull() && s.textureA.width() > 0 && s.textureA.height() > 0) {
        QImage tex = s.textureA.format() == QImage::Format_ARGB32_Premultiplied
                         ? s.textureA
                         : s.textureA.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QBrush b(tex);
        b.setTransform(QTransform::fromScale(sw / tex.width(), sh / tex.height()));
        fillBrush = b;
    } else {
        fillBrush = QBrush(s.colorA);
    }
    painter.setBrush(fillBrush);
    painter.setPen(Qt::NoPen);
    painter.drawRect(QRectF(sx0, sy0, sw, sh));

    // Sticker border/edge.
    if (!s.colorB.isValid() && !s.useTextureB) {
        // default border color
    }
    if (s.useTextureB && !s.textureB.isNull() && s.textureB.width() > 0 && s.textureB.height() > 0) {
        QBrush edgeBrush(s.textureB);
        edgeBrush.setTransform(QTransform::fromScale(sw / s.textureB.width(), sh / s.textureB.height()));
        painter.setBrush(edgeBrush);
    } else {
        painter.setBrush(s.colorB);
    }
    painter.setPen(QPen(s.colorB, std::max(1.0, s.size * 0.15)));
    painter.drawRect(QRectF(sx0, sy0, sw, sh));

    painter.restore();
}

/// Render the sticker cutout pattern.
void paintStickerCutout(QPainter& painter, int width, int height, double time,
                        const StickerCutoutStyle& s) {
    if (width <= 0 || height <= 0) return;
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Backdrop so the sticker sheet is opaque like the other source generators.
    if (s.background.isValid())
        painter.fillRect(QRect(0, 0, width, height), s.background);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double sp = std::max(1.0, s.spacing);
    const double sz = std::max(1.0, s.size);

    // Determine grid layout based on mode.
    if (s.mode == QStringLiteral("grid")) {
        // Uniform grid of stickers.
        const int cols = static_cast<int>(std::ceil(w / sp)) + 1;
        const int rows = static_cast<int>(std::ceil(h / sp)) + 1;
        for (int r = 0; r <= rows; ++r) {
            for (int c = 0; c <= cols; ++c) {
                const double x = c * sp - (w - cols * sp) * 0.5;
                const double y = r * sp - (h - rows * sp) * 0.5;
                drawSticker(painter, x, y, s, w, h);
            }
        }
    } else if (s.mode == QStringLiteral("random")) {
        // Pseudo-random placement using a simple xorshift seeded by s.seed.
        uint32_t state = static_cast<uint32_t>(s.seed * 7.0 + 13.0);
        auto xorshift = [&]() -> uint32_t {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        };
        const int count = std::max(1, static_cast<int>(std::min(w, h) / sp));
        for (int i = 0; i < count; ++i) {
            uint32_t s1 = xorshift();
            uint32_t s2 = xorshift();
            double x = ((s1 & 0x7FFFFF) / 8388608.0) * w;  // [0, w)
            double y = ((s2 & 0x7FFFFF) / 8388608.0) * h;  // [0, h)
            // keep a minimum distance from edges
            x = std::clamp(x, 0.0, w - sz);
            y = std::clamp(y, 0.0, h - sz);
            drawSticker(painter, x, y, s, w, h);
        }
    } else {
        // "aligned" mode: rows aligned left, staggered like a brick wall.
        const int cols = static_cast<int>(std::ceil(w / sp)) + 1;
        const int rows = static_cast<int>(std::ceil(h / sp)) + 1;
        for (int r = 0; r < rows; ++r) {
            const double y = r * sp - (h - rows * sp) * 0.5;
            const int startC = (r & 1) ? 1 : 0; // stagger every other row
            for (int c = startC; c <= cols; c += 2) {
                double x = c * sp - (w - cols * sp) * 0.5;
                // keep within bounds
                if (x < 0) x = 0;
                if (x + sz > w) x = w - sz;
                drawSticker(painter, x, y, s, w, h);
            }
        }
    }
}

} // namespace rona::visual