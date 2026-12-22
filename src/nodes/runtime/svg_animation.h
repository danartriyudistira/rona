#pragma once

#include <QImage>
#include <QString>

namespace rona::render {

/// Rasterises an SVG document. Static documents use the same image cache as before; documents
/// containing SMIL animations (animateTransform / animate on transform, d, opacity, ...)
/// are evaluated at `timeSeconds` and re-rendered for that frame.
QImage renderSvgDocument(const QString& document, int width, int height, const QString& fit,
                         double timeSeconds);
QImage renderSvgFile(const QString& path, int width, int height, const QString& fit,
                     double timeSeconds);

} // namespace rona::render
