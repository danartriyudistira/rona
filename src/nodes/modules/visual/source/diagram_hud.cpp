#include "nodes/modules/visual/source/diagram_hud.h"

#include <QPainter>
#include <QFontDatabase>

namespace rona::visual {

/// Paint a single line of text centred at (cx, cy).
static void paintText(QPainter& painter, const QString& txt, double cx, double cy,
                      double fontSize, const QColor& col) {
    QFont f = painter.font();
    f.setPointSizeF(fontSize);
    painter.setFont(f);
    painter.setPen(col);
    // Draw text with a tiny shadow for readability.
    painter.drawText(QRectF(cx - 50, cy - fontSize * 0.6, 100, fontSize * 1.2), txt,
                     QTextOption(Qt::AlignHCenter | Qt::AlignVCenter));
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
        // Resolution + aspect ratio.
        QString resTxt = QString("%1 x %2").arg(static_cast<int>(s.width))
                               .arg(static_cast<int>(s.height));
        QString aspectTxt;
        if (s.showAspect) {
            const double ar = s.height > 0.0 ? s.width / s.height : 0.0;
            aspectTxt = QStringLiteral("%1:1").arg(ar, 0, 'f', 2);
        }
        QString fpsTxt;
        if (s.showFPS) {
            fpsTxt = QString("FPS: --"); // placeholder
        }
        QString nodeTxt;
        if (s.showNodeCount) {
            nodeTxt = QString("Nodes: --"); // placeholder
        }

        int ty = 0;
        paintText(painter, resTxt, cx, cy - ty - fw * 1.5, fw, s.colorA); ty += fw * 2.5;
        if (!aspectTxt.isEmpty()) {
            paintText(painter, aspectTxt, cx, cy - ty - fw * 1.5, fw, s.colorB); ty += fw * 2.5;
        }
        if (!fpsTxt.isEmpty()) {
            paintText(painter, fpsTxt, cx, cy - ty - fw * 1.5, fw, s.ink); ty += fw * 2.5;
        }
        if (!nodeTxt.isEmpty()) {
            paintText(painter, nodeTxt, cx, cy - ty - fw * 1.5, fw, s.ink); ty += fw * 2.5;
        }
    } else if (s.mode == QStringLiteral("colour_swatch")) {
        // Simple colour swatch display.
        const double sw = (w - 3 * pad) / 2.0;
        const double sh = (h - 3 * pad) / 2.0;

        // colour A swatch.
        painter.setBrush(s.colorA);
        painter.setPen(QColor(80, 80, 80, 200));
        painter.drawRoundedRect(QRectF(pad, pad, sw, sh), 6, 6);
        paintText(painter, "A", pad + sw / 2.0, pad + sh / 2.0 + fw * 0.2, fw, s.ink);

        // colour B swatch.
        painter.setBrush(s.colorB);
        painter.setPen(QColor(80, 80, 80, 200));
        painter.drawRoundedRect(QRectF(pad + sw + pad, pad, sw, sh), 6, 6);
        paintText(painter, "B", pad + sw + pad + sw / 2.0, pad + sh / 2.0 + fw * 0.2, fw, s.ink);

        // background swatch.
        painter.setBrush(s.background);
        painter.setPen(QColor(80, 80, 80, 200));
        painter.drawRoundedRect(QRectF(pad + 2 * (sw + pad), pad, sw, sh), 6, 6);
        paintText(painter, "BG", pad + 2 * (sw + pad) + sw / 2.0, pad + sh / 2.0 + fw * 0.2, fw, s.ink);
    }
}

} // namespace rona::visual