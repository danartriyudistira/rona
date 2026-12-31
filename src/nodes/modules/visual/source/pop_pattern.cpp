#include "nodes/modules/visual/source/pop_pattern.h"

#include <algorithm>
#include <cmath>

#include <QBrush>
#include <QPainterPath>
#include <QTransform>

namespace rona::visual {

double popHash01(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<double>(h & 0xFFFFFFu) / 16777215.0;
}

namespace {

/// Builds the brush for a palette slot. A texture slot maps the incoming image across the
/// whole canvas (so shapes reveal the matching region, like a clipped fill), falling back to
/// the solid colour when no usable texture is present.
QBrush slotBrush(const QColor& solid, bool useTexture, const QImage& texture, double w,
                 double h) {
    if (useTexture && !texture.isNull() && texture.width() > 0 && texture.height() > 0) {
        QImage src = texture.format() == QImage::Format_ARGB32_Premultiplied
                         ? texture
                         : texture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QBrush brush(src);
        brush.setTransform(QTransform::fromScale(w / static_cast<double>(src.width()),
                                                 h / static_cast<double>(src.height())));
        return brush;
    }
    return QBrush(solid);
}

} // namespace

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

    const QBrush brushA = slotBrush(s.colorA, s.useTextureA, s.textureA, w, h);
    const QBrush brushB = slotBrush(s.colorB, s.useTextureB, s.textureB, w, h);
    const QBrush brushC = slotBrush(s.colorC, s.useTextureC, s.textureC, w, h);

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
                const QBrush& base = ((row & 1) == 0) ? brushA : brushB;
                painter.setPen(Qt::NoPen);
                painter.setBrush(base);
                painter.drawEllipse(QPointF(cx, cy), cell * 0.64, cell * 0.64);
                for (int k = 0; k < 4; ++k) {
                    const double rr = cell * (0.57 - k * 0.125);
                    const QBrush arcBrush =
                        (k == 0) ? QBrush(s.ink)
                                 : ((k & 1) ? brushC : QBrush(s.background.lighter(150)));
                    QPen pen(arcBrush, std::max(1.0, cell * (k == 0 ? 0.040 : 0.055)));
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);
                    painter.drawArc(QRectF(cx - rr, cy - rr, 2.0 * rr, 2.0 * rr), 0, 180 * 16);
                }
            }
        }
    } else if (s.mode == QStringLiteral("hazard_stripes")) {
        // Primary slot is the hazard ground (solid or texture), ink makes the stripes.
        painter.fillRect(QRectF(0, 0, w, h), brushA);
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
            const double rowOff =
                (static_cast<int>(std::round(y / spacing)) & 1) ? spacing * 0.5 : 0.0;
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
        painter.setBrush(brushB);
        painter.drawPath(dotsA);
        painter.setBrush(brushC);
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
        painter.setBrush(brushC);
        painter.drawPath(shard(0.90, 0.72, 0.08, 0.20));
        painter.setBrush(QColor(255, 255, 255, 235));
        painter.drawPath(shard(0.72, 0.20, 0.16, 0.05));
        painter.drawPath(shard(0.18, 0.30, 0.20, 0.045));
    } else if (s.mode == QStringLiteral("radial_city_bokeh")) {
        const QPointF center(w * 0.5, h * 0.53);
        const double breathe = 1.0 + 0.025 * std::sin(t * 2.2);
        const int towers = std::clamp(static_cast<int>(std::lround(s.density)), 6, 24);
        const double rot = angleRad + t * 0.12;
        const QBrush palette[4] = {brushA, brushB, brushC, QBrush(s.ink)};
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < towers; ++i) {
                if ((i & 1) != pass) continue;
                const double a = rot + tau * static_cast<double>(i) / towers;
                const double ca = std::cos(a), sa = std::sin(a);
                const bool big = (i & 1) == 0;
                const double inner = minDim * (pass == 0 ? 0.10 : 0.08) * breathe;
                const double outer = minDim * (0.36 + (big ? 0.10 : 0.02)) * breathe;
                const double halfW =
                    minDim * (big ? 0.060 : 0.040) * (0.85 + 0.25 * popHash01(i * 131u + 7u));
                auto pt = [&](double r, double side) {
                    return QPointF(center.x() + ca * r - sa * side,
                                   center.y() + sa * r + ca * side);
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
        painter.setPen(QPen(brushC, std::max(2.0, minDim * 0.010)));
        painter.drawPath(portal);
        QPainterPath innerPortal;
        for (int k = 0; k < 4; ++k) {
            const double a = -rot * 1.3 + k * tau / 4.0;
            const QPointF p(center.x() + std::cos(a) * pr * 0.55,
                            center.y() + std::sin(a) * pr * 0.55);
            if (k == 0) innerPortal.moveTo(p); else innerPortal.lineTo(p);
        }
        innerPortal.closeSubpath();
        painter.setBrush(brushB);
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
            const double rad = minDim * (0.10 + 0.42 * (0.35 + 0.65 * std::fmod(
                h2 + std::fabs(std::sin(t * 0.4 + i)) * 0.15, 1.0)));
            const QPointF p(center.x() + std::cos(ang) * rad,
                            center.y() + std::sin(ang) * rad * 0.86);
            const double rr = minDim * (0.006 + 0.024 * h3 * h3);
            painter.setPen(i % 3 == 0 ? QPen(s.ink, std::max(1.2, minDim * 0.004)) : Qt::NoPen);
            painter.setBrush(palette[(i + 1) % 4]);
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
                QBrush fill = brushA;
                if (pick == 1) fill = brushB;
                else if (pick == 2) fill = brushC;
                else if (pick == 3) fill = QBrush(s.ink);
                else if (pick == 4) fill = QBrush(s.background.lighter(145));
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
                    painter.setBrush(pick == 0 ? QBrush(s.ink) : (pick == 2 ? brushB : brushA));
                    painter.drawEllipse(ctr, rr, rr);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(pick == 0 ? brushC : QBrush(s.background));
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
        const QBrush rayBrushes[4] = {brushB, brushA, brushC, QBrush(s.ink)};
        for (int i = 0; i < rays; ++i) {
            const double a0 = rot + tau * i / rays;
            const double wFrac =
                0.62 + 0.24 * std::sin(i * 2.3 + s.seed + std::sin(t * 0.4 + i));
            const double a1 = a0 + (tau / rays) * std::clamp(wFrac, 0.40, 0.96);
            QPainterPath wedge;
            wedge.moveTo(center);
            wedge.lineTo(center.x() + std::cos(a0) * maxR, center.y() + std::sin(a0) * maxR);
            wedge.lineTo(center.x() + std::cos(a1) * maxR, center.y() + std::sin(a1) * maxR);
            wedge.closeSubpath();
            painter.setPen(Qt::NoPen);
            painter.setBrush(rayBrushes[(i + static_cast<int>(s.seed)) & 3]);
            painter.drawPath(wedge);
        }
        // Ben-Day dot halo around the burst center.
        const double spacing = std::max(8.0, minDim / 46.0);
        QPainterPath dots;
        for (double y = -spacing; y < h + spacing; y += spacing) {
            const double rowOff =
                (static_cast<int>(std::round(y / spacing)) & 1) ? spacing * 0.5 : 0.0;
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
        const int starPoints =
            std::clamp(8 + static_cast<int>(std::lround(s.density * 0.25)), 8, 16);
        const double outerR =
            minDim * (0.19 + 0.02 * std::sin(t * 2.1)) * (0.85 + 0.3 * s.warp);
        const double innerR = outerR * 0.48;
        QPainterPath star;
        for (int i = 0; i < starPoints * 2; ++i) {
            const double a = rot * 1.4 + i * tau / (starPoints * 2);
            const double r = (i & 1) ? innerR : outerR;
            const QPointF p(center.x() + std::cos(a) * r, center.y() + std::sin(a) * r);
            if (i == 0) star.moveTo(p); else star.lineTo(p);
        }
        star.closeSubpath();
        painter.setBrush(brushC);
        painter.setPen(QPen(s.ink, std::max(2.0, minDim * 0.009)));
        painter.drawPath(star);
        painter.setBrush(s.ink);
        painter.setPen(QPen(QColor(255, 255, 255, 220), std::max(1.0, minDim * 0.004)));
        const double innerStar = innerR * 0.55;
        painter.drawEllipse(center, innerStar, innerStar);
    }
    painter.restore();
}

} // namespace rona::visual
