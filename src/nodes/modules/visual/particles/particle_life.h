#pragma once

#include <QColor>
#include <QImage>

#include <array>
#include <cstdint>
#include <vector>

namespace rona::nodes {

/// Parameters for the standalone `particle_life` visual source. The simulation is a
/// stateful, fixed-timestep Particle Life system (attraction/repulsion force matrix per
/// particle type, toroidal wrap, density limit) rendered by a CPU reference renderer.
struct ParticleLifeParams {
    int count = 800;             ///< 80..1600 particles (fixed cost per step via grid)
    int types = 5;               ///< 2..10 particle types
    float timeScale = 1.0f;      ///< simulation speed multiplier
    float dt = 1.0f / 60.0f;     ///< fixed physics step
    float damping = 0.88f;       ///< velocity damping per step
    float repulsionRadius = 0.03f; ///< world units (region height = 1.0)
    float interactionRadius = 0.15f;
    float densityLimit = 6.0f;
    float forceScale = 2.0f;
    float seedValue = 7.0f;
    float pointSize = 3.0f;      ///< particle radius at 720p
    float opacity = 1.0f;
    float glow = 0.55f;
    bool additive = true;
    QColor background = QColor("#05070B");
    float backgroundOpacity = 0.0f;
    int warmupSteps = 60;        ///< deterministic pre-roll so patterns are visible at start
    /// Optional manual force matrix (types*types, row = type_a, col = type_b). When empty,
    /// a seeded random matrix is generated on reset.
    std::vector<float> forceMatrix;
};

/// Persistent state for one particle_life node instance.
struct ParticleLifeSim {
    uint64_t nodeId = 0;
    uint64_t paramKey = 0;
    int count = 0;
    int types = 0;
    float worldW = 1.0f;
    float worldH = 1.0f;
    std::vector<float> posX, posY;
    std::vector<float> velX, velY;
    std::vector<float> nextX, nextY;
    std::vector<float> nextVX, nextVY;
    std::vector<uint8_t> type;
    std::vector<float> forces; ///< types*types force matrix (used row-major)
    double lastTime = 0.0;
    double accumulator = 0.0;
    bool valid = false;
    // Reusable scratch buffers for the spatial grid step.
    std::vector<uint32_t> cellStart;
    std::vector<uint32_t> cellItems;
    std::vector<uint32_t> cellOf;
    std::vector<uint32_t> cellCursor;
};

/// Deterministic hash of the simulation-relevant parameters. Changing the hash resets the
/// simulation (new seed/count/types/forces/interaction radii).
uint64_t particleLifeParamKey(const ParticleLifeParams& params);

/// Resets (and warms up) the simulation state for the given node/parameters.
void resetParticleLifeSim(ParticleLifeSim& sim, uint64_t nodeId, uint64_t paramKey,
                          const ParticleLifeParams& params, float worldW, float worldH);

/// Advances the fixed-timestep simulation to `time`. Handles reset on large/backward time
/// jumps so scrubbing or retriggering starts cleanly from the seeded initial state.
void advanceParticleLifeSim(ParticleLifeSim& sim, const ParticleLifeParams& params,
                            float worldW, float worldH, double time);

/// Renders the current simulation state to `output` (premultiplied ARGB32).
void renderParticleLifeImage(QImage& output, const ParticleLifeSim& sim,
                             const ParticleLifeParams& params, int width, int height,
                             double time);

} // namespace rona::nodes
