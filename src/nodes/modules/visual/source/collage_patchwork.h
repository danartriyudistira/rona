#pragma once

#include <cstdint>

#include <QColor>
#include <QImage>

class QPainter;

namespace rona::visual {

/// Style parameters for the collage/patchwork pattern generator.
/// Renders a grid of rectangular patches, each filled with either a solid colour
/// or a texture from a connected node. Patches may have randomized rotation and
/// varying sizes to create a collage aesthetic.
struct CollagePatchworkStyle {
    QString mode;          // "grid", "random", "brick", "organic"
    QColor colorA;         // Patch fill colour A (solid or texture-backed)
    QColor colorB;         // Patch border / seam colour
    QColor background;     // Backdrop behind the patchwork
    QColor ink;            // Ink / seam highlight colour
    bool useTextureA = false;   // whether colorA is a texture
    bool useTextureB = false;   // whether colorB is a texture
    QImage textureA;       // texture slot A (patch fill)
    QImage textureB;       // texture slot B (patch border/seam)
    double gridSize = 40.0; // nominal patch size (pixels)
    double variation = 15.0; // size variation amount (percent)
    double rotation = 0.0;   // overall rotation (degrees)
    double spacing = 5.0;    // space between patches (pixels)
    double opacity = 1.0;    // overall opacity
    double seed = 7.0;       // random seed for "random" / "organic" modes
};

/// Paint the collage/patchwork arrangement into an existing painter context.
void paintCollagePatchwork(QPainter& painter, int width, int height, double time,
                           const CollagePatchworkStyle& style);

} // namespace rona::visual