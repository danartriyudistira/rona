#pragma once

#include <QColor>
#include <QImage>

#include <cstdint>

namespace rona::render {

/// Controls for the Particle Morph visual node. Values mirror the on-screen module:
/// motion (blow/kick/gather/depth/line angle), travel mode, and the analysis layers
/// (trackers, hairline, planes, lines, ruler).
struct ParticleMorphSettings {
    int count = 7000;      ///< grains in the cloud
    float size = 2.2f;     ///< grain size at 720p
    float blow = 80.0f;    ///< 0..100, how hard the sand is blown off the picture
    float kick = 99.0f;    ///< 0..100, how fast grains leave the picture
    float gather = 33.0f;  ///< 0..100, how fast grains settle into the next picture
    float depth = 80.0f;   ///< 0..100, z spread read into size/parallax
    float angle = 99.0f;   ///< degrees, direction of the blow and the hairline streaks
    bool nearest = true;   ///< true: nearest match, false: fly to a new place
    float speed = 0.16f;   ///< morph cycles per second (ping-pong A -> B -> A)
    bool trackers = true;
    bool hairline = true;
    bool planes = true;
    bool lines = true;
    bool ruler = false;
    bool dense = true;     ///< tracker density: dense vs sparse
    float glow = 0.45f;    ///< 0..1 bloom on bright grains
    uint32_t seed = 7;
    QColor tint{255, 255, 255};
    QColor backdrop{0, 0, 0};
    float backdropOpacity = 0.0f;
};

/// Draws one frame of the particle morph. `from` and `to` are the two pictures the sand
/// travels between; when either is null the built-in targets are used so the module can
/// run on its own.
QImage renderParticleMorph(const ParticleMorphSettings& settings, const QImage& from,
                           const QImage& to, double time, int width, int height,
                           QImage* reuseTarget = nullptr);

} // namespace rona::render
