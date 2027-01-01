#pragma once

#include <cstdint>

#include <QColor>
#include <QImage>

class QPainter;

namespace rona::visual {

/// Style parameters for the sticker cutout pattern generator.
/// The node renders a solid or textured backdrop and cuts out sticker-shaped
/// regions that reveal the underlying canvas/texture, creating a "sticker sheet" look.
struct StickerCutoutStyle {
    QString mode;          // "grid", "random", "aligned"
    QColor colorA;         // Sticker fill colour (solid or texture-backed)
    QColor colorB;         // Sticker border / edge colour
    QColor background;     // Backdrop behind stickers
    QColor ink;            // Ink / outline colour for sticker edges
    bool useTextureA = false;  // whether colorA is a texture
    bool useTextureB = false;  // whether colorB is a texture
    QImage textureA;       // texture slot A (sticker fill)
    QImage textureB;       // texture slot B (sticker border)
    double spacing = 20.0; // spacing between stickers (pixels)
    double size = 30.0;    // sticker size (pixels)
    double variation = 0.0; // random per-sticker size variation (percent)
    double opacity = 1.0;  // overall opacity
    double seed = 7.0;     // random seed for "random" mode
};

/// Paint the sticker-cutout sheet into an existing painter context.
void paintStickerCutout(QPainter& painter, int width, int height, double time,
                        const StickerCutoutStyle& style);

} // namespace rona::visual