#pragma once

#include <cstdint>

#include <QColor>
#include <QImage>
#include <QPainter>

namespace rona::visual {

/// Style parameters for the procedural pop-art / maximalist print pattern generator.
/// Each of the three palette slots (Primary / Secondary / Accent) is either a solid
/// colour or a texture sampled from a connected node image.
struct PopPatternStyle {
    QString mode;
    QColor colorA;
    QColor colorB;
    QColor colorC;
    QColor ink;
    QColor background;
    bool useTextureA = false;
    bool useTextureB = false;
    bool useTextureC = false;
    QImage textureA;
    QImage textureB;
    QImage textureC;
    double density = 18.0;
    double speed = 0.25;
    double angle = 0.0;
    double warp = 0.35;
    double seed = 7.0;
    double backdrop = 1.0;
};

double popHash01(uint32_t h);
void paintPopPattern(QPainter& painter, int width, int height, double time,
                     const PopPatternStyle& style);

} // namespace rona::visual
