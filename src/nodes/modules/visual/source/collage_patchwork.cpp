#include "nodes/modules/visual/source/collage_patchwork.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QPainter>
#include <QTransform>

namespace rona::visual {

namespace {

/// Stable per-cell pseudo-random value in [0,1) so grid variation does not
/// depend on evaluation order.
double cellRandom(int col, int row, int salt) {
    uint32_t h = static_cast<uint32_t>(col) * 73856093u ^
                 static_cast<uint32_t>(row) * 19349663u ^
                 static_cast<uint32_t>(salt) * 83492791u;
    h ^= h >> 13;
    h *= 1274126177u;
    h ^= h >> 16;
    return static_cast<double>(h & 0xFFFFu) / 65536.0;
}

/// Advance the xorshift generator and return a uniform value in [0,1).
/// Every independent random quantity must call this separately; reusing one
/// state value for two coordinates correlates them onto a diagonal.
double nextUnit(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<double>(state & 0x7FFFFFu) / 8388608.0;
}

/// Compute a random but seeded size factor in [1-variation, 1+variation] percent.
double patchSizeFactor(uint32_t& state, double variation) {
    const double r = nextUnit(state);
    return 1.0 + variation / 100.0 * (2.0 * r - 1.0); // [-variation%, +variation%]
}

/// Compute a random rotation angle in degrees based on seed state.
double rotationAngle(uint32_t& state) {
    return nextUnit(state) * 360.0;
}

/// Draw one patch at (px, py) with given width/height using the style.
void drawPatch(QPainter& painter, double px, double py,
               double pw, double ph, const CollagePatchworkStyle& s) {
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

} // namespace

/// Render the collage/patchwork pattern.
void paintCollagePatchwork(QPainter& painter, int width, int height, double time,
                           const CollagePatchworkStyle& s) {
    (void)time;
    if (width <= 0 || height <= 0) return;
    painter.setRenderHint(QPainter::Antialiasing, true);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double gs = std::max(8.0, s.gridSize);
    const double sp = std::max(0.5, s.spacing);
    const double var = std::max(0.0, s.variation);
    uint32_t seedState = static_cast<uint32_t>(s.seed * 7.0 + 13.0);

    if (s.mode == QStringLiteral("grid")) {
        // Regular grid. Patches live inside fixed cells whose pitch includes
        // the spacing, so neighbouring patches never overlap. Size variation
        // only shrinks a patch within its cell (kept centred).
        const double pitchX = gs + sp;
        const double pitchY = gs + sp;
        const int cols = std::max(1, static_cast<int>(std::ceil((w + sp) / pitchX)));
        const int rows = std::max(1, static_cast<int>(std::ceil((h + sp) / pitchY)));
        const double totalW = cols * gs + (cols - 1) * sp;
        const double totalH = rows * gs + (rows - 1) * sp;
        const double originX = (w - totalW) * 0.5;
        const double originY = (h - totalH) * 0.5;
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                const double shrinkX =
                    1.0 - (var / 100.0) * (0.25 + 0.75 * cellRandom(c, r, 1));
                const double shrinkY =
                    1.0 - (var / 100.0) * (0.25 + 0.75 * cellRandom(c, r, 2));
                const double pw = gs * std::clamp(shrinkX, 0.55, 1.0);
                const double ph = gs * std::clamp(shrinkY, 0.55, 1.0);
                const double cellX = originX + c * pitchX;
                const double cellY = originY + r * pitchY;
                const double px = cellX + (gs - pw) * 0.5;
                const double py = cellY + (gs - ph) * 0.5;
                painter.save();
                painter.translate(px + pw * 0.5, py + ph * 0.5);
                painter.rotate(s.rotation);
                painter.translate(-(px + pw * 0.5), -(py + ph * 0.5));
                drawPatch(painter, px, py, pw, ph, s);
                painter.restore();
            }
        }
    } else if (s.mode == QStringLiteral("random")) {
        // Randomly placed patches with size variation. Each coordinate and
        // size draws an independent RNG value for uniform scatter.
        uint32_t state = seedState;
        const int count = std::clamp(
            static_cast<int>(w * h / std::max(1.0, gs * gs) * 0.4), 6, 160);
        for (int i = 0; i < count; ++i) {
            const double pw = gs * std::abs(patchSizeFactor(state, var));
            const double ph = gs * std::abs(patchSizeFactor(state, var));
            double sx = nextUnit(state) * std::max(1.0, w - pw);
            double sy = nextUnit(state) * std::max(1.0, h - ph);
            painter.save();
            painter.translate(sx + pw * 0.5, sy + ph * 0.5);
            painter.rotate(rotationAngle(state));
            painter.translate(-(sx + pw * 0.5), -(sy + ph * 0.5));
            drawPatch(painter, sx, sy, pw, ph, s);
            painter.restore();
        }
    } else if (s.mode == QStringLiteral("brick")) {
        // Brick-staggered layout (rows offset like a brick wall).
        const int cols = static_cast<int>(std::ceil(w / gs)) + 1;
        const int rows = static_cast<int>(std::ceil(h / (gs * 0.75))) + 1;
        for (int r = 0; r < rows; ++r) {
            const double y = r * gs * 0.75; // 75% vertical overlap
            const int startC = (r & 1) ? 1 : 0;
            for (int c = startC; c < cols; c += 2) {
                double pw = gs * (1.0 + var / 100.0 * (2.0 * ((c + r) & 7) / 8.0 - 1.0));
                double ph = gs * 0.75;
                painter.save();
                painter.translate(c * gs, y);
                painter.rotate(s.rotation);
                drawPatch(painter, 0, 0, pw, ph, s);
                painter.restore();
            }
        }
    } else {
        // "organic" mode: overlapping irregular shapes scattered uniformly.
        uint32_t state = seedState;
        const int count = std::clamp(
            static_cast<int>(w * h / std::max(1.0, gs * gs) * 0.6), 8, 180);
        for (int i = 0; i < count; ++i) {
            const double pw = gs * (0.8 + var / 100.0 * nextUnit(state));
            const double ph = gs * (0.8 + var / 100.0 * nextUnit(state));
            double sx = nextUnit(state) * std::max(1.0, w - pw * 1.5);
            double sy = nextUnit(state) * std::max(1.0, h - ph * 1.5);
            painter.save();
            painter.translate(sx + pw * 0.5, sy + ph * 0.5);
            painter.rotate(rotationAngle(state));
            painter.translate(-(sx + pw * 0.5), -(sy + ph * 0.5));
            drawPatch(painter, sx, sy, pw, ph, s);
            painter.restore();
        }
    }
}

} // namespace rona::visual
