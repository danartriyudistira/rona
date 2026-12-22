#pragma once

#include <cstdint>
#include <vector>

#include <QColor>
#include <QImage>
#include <QString>

namespace rona::nodes {

struct ParticlePoint {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float age = 0.5f;
    float life = 1.0f;
    float seed = 0.0f;
    float size = 1.0f;
};

struct OrbitCameraState {
    bool valid = false;
    float yaw = 28.0f;
    float pitch = 18.0f;
    float roll = 0.0f;
    float distance = 4.2f;
    float fov = 55.0f;
    float zoom = 1.0f;
    float targetX = 0.0f, targetY = 0.0f, targetZ = 0.0f;
};

struct ParticleState {
    bool valid = false;
    bool hasCamera = false;
    std::vector<ParticlePoint> points;
    OrbitCameraState camera;
};

struct ParticleRenderParams {
    int width = 1280;
    int height = 720;
    float size = 4.2f;
    float opacity = 1.0f;
    float glow = 0.65f;
    float depthFade = 0.65f;
    float sizeOverLife = -0.45f;
    float lifetimeFade = 0.7f;
    float frames = 1.0f;
    bool additive = true;
    bool depthSort = true;
    bool useSprite = true;
    QColor colorA = QColor("#FFF4D6");
    QColor colorB = QColor("#FFB020");
    QColor colorC = QColor("#FF2D55");
    QColor background = QColor("#05070B");
    float backgroundAlpha = 1.0f;
};

// Deterministic analytic 3D point-cloud pipeline used by `points_generator`,
// `particle_simulate`, `orbit_camera` and `particle_render`.
void generateParticleState(ParticleState& out, const QString& shape, int count, float radius,
                           float spread, float size, float seedValue, const QImage* texture);
void simulateParticleState(ParticleState& out, const ParticleState* in, double time,
                           float lifetime, float speed, float spread, float gravity,
                           float turbulence, float turbScale, float air, float swirl,
                           float timeScale, float seedValue, float sizeScale);
ParticleState applyOrbitCameraState(const ParticleState* in, double time, float yaw, float pitch,
                                    float roll, float distance, float fov, float zoom,
                                    float autoOrbit, float targetX, float targetY, float targetZ);
void renderParticleImage(QImage& output, const ParticleState& state, OrbitCameraState cam,
                         const QImage* sprite, const QImage* gradient,
                         const ParticleRenderParams& p, double time);

} // namespace rona::nodes
