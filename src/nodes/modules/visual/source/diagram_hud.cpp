#include "nodes/modules/visual/source/diagram_hud.h"

#include <algorithm>

#include <QFontMetrics>
#include <QPainter>
#include <QFontDatabase>
#include <QVector>

namespace rona::visual {

/// Paint one line of text centred at (cx, cy). The rect is derived from the
/// measured text width so long strings (e.g. "1920 x 1080") are never clipped.
static void paintText(QPainter& painter, const QString& txt, double cx, double cy,
                      double fontSize, const QColor& col) {
    QFont f = painter.font();
    f.setPointSizeF(fontSize);
    painter.setFont(f);
    const QFontMetrics metrics(f);
    const double textWidth = metrics.horizontalAdvance(txt);
    const QRectF rect(cx - textWidth * 0.5 - 12.0, cy - fontSize * 0.85,
                      textWidth + 24.0, fontSize * 1.7);
    painter.setPen(col);
    painter.drawText(rect, txt, QTextOption(Qt::AlignHCenter | Qt::AlignVCenter));
}

/// Render the HUD diagram.
void paintDiagramHUD(QPainter& painter, int width, int height, double /*time*/,
                     const DiagramHUDStyle& s) {
    if (width <= 0 || height <= 0) return;
    painter.setRenderHint(QPainter::Antialiasing, true);

    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double pad = std::max(4.0, s.padding);
    const double fw = std::max(8.0, s.fontSize);

    // Fill background.
    painter.fillRect(QRectF(0, 0, w, h), s.background);

    // Draw a subtle inner rectangle to delimit the HUD area.
    painter.setPen(QColor(60, 60, 60, 180));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(pad, pad, w - 2 * pad, h - 2 * pad));

    const double cx = w / 2.0;
    const double cy = h / 2.0;

    if (s.mode == QStringLiteral("resolution") || s.mode == QStringLiteral("frame_info")) {
        struct HudLine {
            QString text;
            QColor color;
        };
        QVector<HudLine> lines;

        // Resolution + aspect ratio of the actual render target.
        lines.push_back({QString("%1 x %2").arg(width).arg(height), s.colorA});
        if (s.showAspect) {
            const double ar = static_cast<double>(width) / std::max(1, height);
            lines.push_back({QString("%1:1").arg(ar, 0, 'f', 2), s.colorB});
        }
        if (s.showFPS) lines.push_back({QStringLiteral("FPS: --"), s.ink});
        if (s.showNodeCount) lines.push_back({QStringLiteral("Nodes: --"), s.ink});

        // Stack the lines as a vertically centred block.
        const double lineHeight = fw * 1.7;
        double y = cy - static_cast<double>(lines.size() - 1) * lineHeight * 0.5;
        for (const HudLine& line : lines) {
            paintText(painter, line.text, cx, y, fw, line.color);
            y += lineHeight;
        }
    } else if (s.mode == QStringLiteral("colour_swatch")) {
        // Three swatches (A, B, background) share one evenly spaced row that
        // fills the available height.
        constexpr int kCount = 3;
        const double gap = pad * 0.7;
        const double sw = (w - 2.0 * pad - (kCount - 1) * gap) / kCount;
        const double sh = h - 2.0 * pad;
        const QColor darkInk(QStringLiteral("#0A0A0C"));

        struct Swatch {
            QColor fill;
            QColor label;
            QString tag;
        };
        const Swatch swatches[kCount] = {
            {s.colorA, darkInk, QStringLiteral("A")},
            {s.colorB, darkInk, QStringLiteral("B")},
            {s.background, s.ink, QStringLiteral("BG")},
        };

        for (int i = 0; i < kCount; ++i) {
            const double x = pad + i * (sw + gap);
            const QRectF box(x, pad, sw, sh);
            painter.setBrush(swatches[i].fill);
            painter.setPen(QPen(QColor(120, 120, 120, 200), 1.5));
            painter.drawRoundedRect(box, 8.0, 8.0);
            paintText(painter, swatches[i].tag, x + sw * 0.5, pad + sh * 0.5,
                      fw * 1.5, swatches[i].label);
        }
    }
}

} // namespace rona::visual
