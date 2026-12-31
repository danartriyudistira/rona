#include "nodes/modules/visual/source/collage_patchwork.h"

#include <algorithm>
#include <cmath>

#include <QPainter>
#include <QTransform>

namespace rona::visual {

/// Compute a random but seeded size factor in [1-variation, 1+variation] percent.
static double patchSizeFactor(uint32_t& state, double variation) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    double r = (state & 0x7FFFFF) / 8388608.0; // [0,1)
    return 1.0 + variation / 100.0 * (2.0 * r - 1.0); // [-variation%, +variation%]
}

/// Compute a random rotation angle in degrees based on seed state.
static double rotationAngle(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (state & 0x7FFFFF) / 8388608.0 * 360.0;
}

/// Draw one patch at (px, py) with given width/height using the style.
static void drawPatch(QPainter& painter, double px, double py,
                      double pw, double ph, const CollagePatchworkStyle& s,
                      uint32_t& state) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Determine patch fill.
    QBrush fillBrush;
    if (s.useTextureA && !s.textureA.isNull() && s.textureA.width() > 0 && s.textureA.height() > 0) {
        QImage tex = s.textureA.format() == QImage::Format_ARGB32_Premultiplied
                         ? s.textureA
                         : s.textureA.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        // Scale the patch fill to the patch dimensions.
        QBrush b(tex);
        b.setTransform(QTransform::fromScale(pw / tex.width(), ph / tex.height()));
        fillBrush = b;
    } else {
        fillBrush = QBrush(s.colorA);
    }
    painter.setBrush(fillBrush);

    // Determine border/seam colour.
    QColor borderCol = s.useTextureB && !s.textureB.isNull() && s.textureB.width() > 0 && s.textureB.height() > 0
                         ? s.colorB
                         : (s.textureB.isNull() ? s.colorB : QColor());

    // If we have a texture border, draw it differently.
    if (s.useTextureB && !s.textureB.isNull() && s.textureB.width() > 0 && s.textureB.height() > 0) {
        // draw filled patch, then draw a border texture sample
        painter.setPen(Qt::NoPen);
        painter.drawRect(QRectF(px, py, pw, ph));
        // draw a thin ornamental border using the texture scaled small
        const double border = std::max(1.0, std::min(pw, ph) * 0.08);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(255, 255, 255, 200), border));
        painter.drawRect(QRectF(px, py, pw, ph));
    } else {
        painter.setPen(QPen(borderCol, std::max(1.0, std::min(pw, ph) * 0.06)));
        painter.drawRect(QRectF(px, py, pw, ph));
    }

    painter.restore();
}

/// Render the collage/patchwork pattern.
void paintCollagePatchwork(QPainter& painter, int width, int height, double time,
                           const CollagePatchworkStyle& s) {
    if (width <= 0 || height <= 0) return;
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Backdrop visible through the seams between patches.
    if (s.background.isValid())
        painter.fillRect(QRect(0, 0, width, height), s.background);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double gs = std::max(1.0, s.gridSize);
    const double sp = std::max(0.5, s.spacing);
    const double var = std::max(0.0, s.variation);
    uint32_t seedState = static_cast<uint32_t>(s.seed * 7.0 + 13.0);

    if (s.mode == QStringLiteral("grid")) {
        // Regular grid with optional size variation and rotation.
        const int cols = static_cast<int>(std::ceil(w / gs)) + 1;
        const int rows = static_cast<int>(std::ceil(h / gs)) + 1;
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                const double px = c * gs;
                const double py = r * gs;
                double pw = gs * (1.0 + var / 100.0 * (2.0 * ((c * rows + r) & 7) / 8.0 - 1.0));
                double ph = gs * (1.0 + var / 100.0 * (2.0 * ((c + r) & 7) / 8.0 - 1.0));
                // Apply global rotation around centre using a transform.
                painter.save();
                painter.translate(px + pw * 0.5, py + ph * 0.5);
                painter.rotate(s.rotation);
                painter.translate(-(px + pw * 0.5), -(py + ph * 0.5));
                drawPatch(painter, c * gs, r * gs, pw, ph, s, seedState);
                painter.restore();
            }
        }
    } else if (s.mode == QStringLiteral("random")) {
        // Randomly placed patches with size variation.
        uint32_t state = seedState;
        const int count = std::max(4, static_cast<int>(std::min(w, h) / gs * 0.5));
        for (int i = 0; i < count; ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            double sx = ((state & 0x7FFFFF) / 8388608.0) * w;
            double sy = ((state & 0x7FFFFF) / 8388608.0) * h; // simplified
            // Actually use better distribution:
            sx = ((i * 31 + state) & 0x7FFFFF) / 8388608.0 * w;
            sy = ((i * 7331 + state) & 0x7FFFFF) / 8388608.0 * h;
            sx = std::clamp(sx, 0.0, w - gs * 0.5);
            sy = std::clamp(sy, 0.0, h - gs * 0.5);
            double pw = gs * std::abs(patchSizeFactor(state, var));
            double ph = gs * std::abs(patchSizeFactor(state, var));
            painter.save();
            painter.translate(sx + pw * 0.5, sy + ph * 0.5);
            painter.rotate(rotationAngle(state));
            painter.translate(-(sx + pw * 0.5), -(sy + ph * 0.5));
            drawPatch(painter, sx, sy, pw, ph, s, state);
            painter.restore();
        }
    } else if (s.mode == QStringLiteral("brick")) {
        // Brick-staggered layout (rows offset like a brick wall).
        const int cols = static_cast<int>(std::ceil(w / gs)) + 1;
        const int rows = static_cast<int>(std::ceil(h / gs)) + 1;
        for (int r = 0; r < rows; ++r) {
            const double y = r * gs * 0.75; // 75% vertical overlap
            const int startC = (r & 1) ? 1 : 0;
            for (int c = startC; c < cols; c += 2) {
                double pw = gs * (1.0 + var / 100.0 * (2.0 * ((c + r) & 7) / 8.0 - 1.0));
                double ph = gs * 0.75;
                painter.save();
                painter.translate(c * gs, y);
                painter.rotate(s.rotation);
                drawPatch(painter, 0, 0, pw, ph, s, seedState);
                painter.restore();
            }
        }
    } else {
        // "organic" mode: overlapping irregular shapes.
        uint32_t state = seedState;
        const int count = std::max(6, static_cast<int>(std::min(w, h) / gs * 0.8));
        for (int i = 0; i < count; ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            double sx = ((state & 0x7FFFFF) / 8388608.0) * w;
            double sy = ((state & 0x7FFFFF) / 8388608.0) * h;
            sx = std::clamp(sx, 0.0, w - gs * 1.5);
            sy = std::clamp(sy, 0.0, h - gs * 1.5);
            double pw = gs * (0.8 + var / 100.0 * ((state & 0x3FF) / 1024.0));
            double ph = gs * (0.8 + var / 100.0 * (((state >> 10) & 0x3FF) / 1024.0));
            painter.save();
            painter.translate(sx + pw * 0.5, sy + ph * 0.5);
            painter.rotate(rotationAngle(state));
            painter.translate(-(sx + pw * 0.5), -(sy + ph * 0.5));
            drawPatch(painter, sx, sy, pw, ph, s, state);
            painter.restore();
        }
    }
}

} // namespace rona::visual