#pragma once

#include <QColor>
#include <QImage>

namespace rona::render {

/// Controls for the Hyper Cube node: a tesseract (16 vertices, 24 quads) rotated in four
/// dimensions and projected to the frame. Parameter names follow the TouchDesigner
/// component this is based on (3D rotation, hyper rotation, viewing distance).
struct HyperCubeSettings {
    float rot3dX = 190.0f;
    float rot3dY = -70.0f;
    float rot3dZ = 160.0f;
    float hyperX = 180.0f;
    float hyperY = 490.0f;
    float hyperZ = 120.0f;
    float speed = 1.0f;
    float distance = 4.2f;
    float scale = 100.0f;
    float lineWidth = 2.0f;
    float faceAlpha = 0.73f;
    float glow = 0.45f;
    bool edges = true;
    bool faces = true;
    bool dots = false;
    bool bpmSync = false;
    QColor color{93, 255, 0};
    QColor backdrop{0, 0, 0};
    float backdropOpacity = 0.0f;
};

QImage renderHyperCube(const HyperCubeSettings& settings, double time, double beat,
                       int width, int height, QImage* reuseTarget = nullptr);

} // namespace rona::render
