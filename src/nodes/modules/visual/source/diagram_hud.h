#pragma once

#include <cstdint>

#include <QColor>
#include <QImage>

class QPainter;

namespace rona::visual {

/// Style parameters for the HUD diagram pattern generator.
/// Renders a simple information HUD displaying resolution, aspect ratio, and
/// optional colour swatches. Useful for debugging node graphs or displaying
/// composition metadata overlay.
struct DiagramHUDStyle {
    QString mode;          // "resolution", "colour_swatch", "frame_info"
    QColor colorA;         // Primary colour for bars / fills
    QColor colorB;         // Secondary colour for accents / background
    QColor background;     // HUD background colour
    QColor ink;            // Text / grid line colour
    double width = 192.0;  // Canvas width (px)
    double height = 192.0; // Canvas height (px)
    double fontSize = 18.0; // Font size for labels
    double padding = 12.0;  // Padding around content (px)
    double opacity = 1.0;   // Overall opacity
    bool showResolution = true; // show W x H
    bool showAspect = true;   // show aspect ratio
    bool showFPS = false;     // show FPS (placeholder, always 0)
    bool showNodeCount = false; // show placeholder node count
};

/// Paint the diagram/HUD overlay into an existing painter context.
void paintDiagramHUD(QPainter& painter, int width, int height, double time,
                     const DiagramHUDStyle& style);

} // namespace rona::visual