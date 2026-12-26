#include "nodes/modules/visual/particles/particle_life.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rona::nodes {
namespace {

constexpr float kPi = 3.14159265359f;
constexpr int kMaxTypes = 10;
constexpr float kForceMultiplier = 12.0f;
constexpr float kMaxForce = 100.0f;
constexpr int kMaxStepsPerAdvance = 6;

const QColor kPalette[kMaxTypes] = {
    QColor("#00E5FF"), QColor("#FF3B30"), QColor("#34C759"), QColor("#FF2D95"),
    QColor("#FFD60A"), QColor("#3B82F6"), QColor("#FF9F0A"), QColor("#B18CFF"),
    QColor("#2EE59D"), QColor("#FFFFFF"),
};

inline uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

inline float hash01(uint32_t index, uint32_t seed, uint32_t channel) {
    const uint32_t v = hashU32(index * 0x9E3779B1u ^ (seed + 0x7F4A7C15u) ^
                               (channel * 0x85EBCA6Bu));
    return static_cast<float>(v & 0xFFFFFFu) / 16777215.0f;
}

void mixHash(uint64_t& h, const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ull;
    }
}

void mixHashU64(uint64_t& h, uint64_t value) { mixHash(h, &value, sizeof(value)); }
void mixHashFloat(uint64_t& h, float value) { mixHash(h, &value, sizeof(value)); }

void wrapUnit(float& x, float& y, float worldW, float worldH) {
    if (worldW <= 1e-5f) worldW = 1.0f;
    if (worldH <= 1e-5f) worldH = 1.0f;
    x -= std::floor(x / worldW) * worldW;
    y -= std::floor(y / worldH) * worldH;
    if (x >= worldW) x -= worldW;
    if (x < 0.0f) x += worldW;
    if (y >= worldH) y -= worldH;
    if (y < 0.0f) y += worldH;
}

struct ForceAccum {
    float repX = 0.0f, repY = 0.0f;
    float attrPosX = 0.0f, attrPosY = 0.0f;
    float attrNegX = 0.0f, attrNegY = 0.0f;
};

void stepOnce(ParticleLifeSim& sim, const ParticleLifeParams& params, float worldW, float worldH) {
    const int n = sim.count;
    if (n <= 0 || sim.types <= 0) return;
    const float interaction = std::clamp(params.interactionRadius, 0.005f, 1.0f);
    const float repulsion = std::clamp(params.repulsionRadius, 0.0005f, interaction);
    const float dt = std::clamp(params.dt, 0.001f, 0.1f);
    const float damping = std::clamp(params.damping, 0.0f, 0.9995f);
    const float densityLimit = std::max(0.0f, params.densityLimit);
    const float forceScale = std::max(0.0f, params.forceScale);
    const float maxR2 = interaction * interaction;
    const float halfWorldW = worldW * 0.5f;
    const float halfWorldH = worldH * 0.5f;
    const float repR = repulsion;
    const float width = std::max(1e-5f, interaction - repulsion);
    const float halfWidth = width * 0.5f;
    const float midpoint = (repulsion + interaction) * 0.5f;
    const float invRepR = 1.0f / repR;

    // Spatial grid with cell size >= interaction radius so only 3x3 neighbors are checked.
    const float cellSize = std::max({interaction, worldW / 160.0f, worldH / 160.0f, 1e-4f});
    const int gridW = std::max(1, static_cast<int>(std::ceil(worldW / cellSize)));
    const int gridH = std::max(1, static_cast<int>(std::ceil(worldH / cellSize)));
    const uint32_t cellCount = static_cast<uint32_t>(gridW * gridH);
    sim.cellStart.assign(cellCount + 1, 0);
    sim.cellOf.resize(static_cast<size_t>(n));
    sim.cellItems.resize(static_cast<size_t>(n));
    sim.cellCursor.resize(cellCount);
    for (int i = 0; i < n; ++i) {
        int cx = static_cast<int>(std::floor(sim.posX[static_cast<size_t>(i)] / cellSize));
        int cy = static_cast<int>(std::floor(sim.posY[static_cast<size_t>(i)] / cellSize));
        cx = std::clamp(cx, 0, gridW - 1);
        cy = std::clamp(cy, 0, gridH - 1);
        const uint32_t cell = static_cast<uint32_t>(cy * gridW + cx);
        sim.cellOf[static_cast<size_t>(i)] = cell;
        ++sim.cellStart[cell + 1];
    }
    for (uint32_t c = 0; c < cellCount; ++c) sim.cellStart[c + 1] += sim.cellStart[c];
    for (uint32_t c = 0; c < cellCount; ++c) sim.cellCursor[c] = sim.cellStart[c];
    for (int i = 0; i < n; ++i) {
        const uint32_t cell = sim.cellOf[static_cast<size_t>(i)];
        sim.cellItems[sim.cellCursor[cell]++] = static_cast<uint32_t>(i);
    }

    sim.nextX.resize(static_cast<size_t>(n));
    sim.nextY.resize(static_cast<size_t>(n));
    sim.nextVX.resize(static_cast<size_t>(n));
    sim.nextVY.resize(static_cast<size_t>(n));

    for (int i = 0; i < n; ++i) {
        const size_t si = static_cast<size_t>(i);
        const float px = sim.posX[si];
        const float py = sim.posY[si];
        const float vx = sim.velX[si];
        const float vy = sim.velY[si];
        const uint8_t typeA = sim.type[si];
        const int cx = static_cast<int>(sim.cellOf[si]) % gridW;
        const int cy = static_cast<int>(sim.cellOf[si]) / gridW;
        ForceAccum acc;
        float localDensity = 0.0f;
        uint32_t visitedCells[9];
        int visitedCount = 0;
        for (int oy = -1; oy <= 1; ++oy) {
            int ny = cy + oy;
            if (gridH > 1) {
                if (ny < 0) ny += gridH;
                else if (ny >= gridH) ny -= gridH;
            } else {
                ny = 0;
            }
            for (int ox = -1; ox <= 1; ++ox) {
                int nx = cx + ox;
                if (gridW > 1) {
                    if (nx < 0) nx += gridW;
                    else if (nx >= gridW) nx -= gridW;
                } else {
                    nx = 0;
                }
                const uint32_t cell = static_cast<uint32_t>(ny * gridW + nx);
                bool duplicateCell = false;
                for (int v = 0; v < visitedCount; ++v) {
                    if (visitedCells[v] == cell) {
                        duplicateCell = true;
                        break;
                    }
                }
                if (duplicateCell) continue;
                visitedCells[visitedCount++] = cell;
                const uint32_t begin = sim.cellStart[cell];
                const uint32_t end = sim.cellStart[cell + 1];
                for (uint32_t k = begin; k < end; ++k) {
                    const uint32_t j = sim.cellItems[k];
                    if (j == static_cast<uint32_t>(i)) continue;
                    const size_t sj = static_cast<size_t>(j);
                    float dx = px - sim.posX[sj];
                    float dy = py - sim.posY[sj];
                    // Toroidal shortest distance: positions are wrapped into [0, world),
                    // so one branch per axis is enough (no division/round in the hot loop).
                    if (dx > halfWorldW) dx -= worldW;
                    else if (dx < -halfWorldW) dx += worldW;
                    if (dy > halfWorldH) dy -= worldH;
                    else if (dy < -halfWorldH) dy += worldH;
                    const float dist2 = dx * dx + dy * dy;
                    if (dist2 > maxR2) continue;
                    if (dist2 < 1e-10f) {
                        // Deterministic tiny jitter for exactly overlapping particles.
                        const float jx = hash01(j, static_cast<uint32_t>(params.seedValue), 71u) - 0.5f;
                        const float jy = hash01(j, static_cast<uint32_t>(params.seedValue), 72u) - 0.5f;
                        acc.repX += jx * 0.5f;
                        acc.repY += jy * 0.5f;
                        continue;
                    }
                    const float dist = std::sqrt(dist2);
                    const float nxInv = 1.0f / dist;
                    const float nx = dx * nxInv;
                    const float nyv = dy * nxInv;
                    const float weight = std::max(0.0f, 1.0f - dist / interaction);
                    const uint8_t typeB = sim.type[sj];
                    localDensity += typeA == typeB ? weight : weight * 0.5f;
                    const float attraction =
                        sim.forces[static_cast<size_t>(typeA) +
                                   static_cast<size_t>(typeB) * static_cast<size_t>(sim.types)];
                    if (dist < repR) {
                        const float f = (dist * invRepR - 1.0f) * 2.0f;
                        acc.repX += nx * f;
                        acc.repY += nyv * f;
                    } else {
                        const float f = attraction * (1.0f - std::fabs(dist - midpoint) / halfWidth);
                        if (attraction > 0.0f) {
                            acc.attrPosX += nx * f;
                            acc.attrPosY += nyv * f;
                        } else {
                            acc.attrNegX += nx * f;
                            acc.attrNegY += nyv * f;
                        }
                    }
                }
            }
        }
        float densityFactor = 1.0f;
        if (localDensity > densityLimit) {
            densityFactor =
                std::max(0.0f, 1.0f - std::min(localDensity - densityLimit, 1.005f));
        }
        const float totalX =
            (acc.repX + acc.attrNegX + acc.attrPosX * densityFactor) * (-kForceMultiplier * forceScale);
        const float totalY =
            (acc.repY + acc.attrNegY + acc.attrPosY * densityFactor) * (-kForceMultiplier * forceScale);
        float fx = totalX;
        float fy = totalY;
        const float f2 = fx * fx + fy * fy;
        if (f2 > kMaxForce * kMaxForce) {
            const float inv = kMaxForce / std::sqrt(f2);
            fx *= inv;
            fy *= inv;
        }
        float nvx = (vx + fx * dt) * damping;
        float nvy = (vy + fy * dt) * damping;
        float npx = px + nvx * dt;
        float npy = py + nvy * dt;
        wrapUnit(npx, npy, worldW, worldH);
        sim.nextX[si] = npx;
        sim.nextY[si] = npy;
        sim.nextVX[si] = nvx;
        sim.nextVY[si] = nvy;
    }
    sim.posX.swap(sim.nextX);
    sim.posY.swap(sim.nextY);
    sim.velX.swap(sim.nextVX);
    sim.velY.swap(sim.nextVY);
}

inline void blendPixel(QRgb& dst, float r, float g, float b, float a, bool additive) {
    if (a <= 0.0001f) return;
    a = std::min(a, 1.0f);
    const int sr8 = static_cast<int>(std::clamp(r * a, 0.0f, 255.0f));
    const int sg8 = static_cast<int>(std::clamp(g * a, 0.0f, 255.0f));
    const int sb8 = static_cast<int>(std::clamp(b * a, 0.0f, 255.0f));
    const int dr = qRed(dst), dg = qGreen(dst), db = qBlue(dst), da = qAlpha(dst);
    if (additive) {
        const int nr = std::min(255, dr + sr8);
        const int ng = std::min(255, dg + sg8);
        const int nb = std::min(255, db + sb8);
        int na = da;
        if (da < 255) {
            na = std::max(na, std::max(nr, std::max(ng, nb)));
            na = std::min(255, std::max(na, static_cast<int>(a * 255.0f)));
        }
        dst = qRgba(nr, ng, nb, na);
    } else {
        const float inv = 1.0f - a;
        const int nr = std::min(255, sr8 + static_cast<int>(dr * inv));
        const int ng = std::min(255, sg8 + static_cast<int>(dg * inv));
        const int nb = std::min(255, sb8 + static_cast<int>(db * inv));
        int na = std::min(255, static_cast<int>(a * 255.0f + da * inv));
        if (na < 255) {
            dst = qRgba(std::min(nr, na), std::min(ng, na), std::min(nb, na), na);
        } else {
            dst = qRgba(nr, ng, nb, 255);
        }
    }
}

} // namespace

uint64_t particleLifeParamKey(const ParticleLifeParams& params) {
    // Only structural parameters require re-seeding the particle buffers. Physics tuning
    // (radii, damping, density limit, force scale) continues from the current state so
    // dragging those sliders does not restart the simulation every frame.
    uint64_t h = 1469598103934665603ull;
    mixHashU64(h, static_cast<uint64_t>(params.count));
    mixHashU64(h, static_cast<uint64_t>(params.types));
    mixHashFloat(h, params.seedValue);
    if (!params.forceMatrix.empty()) {
        mixHashU64(h, params.forceMatrix.size());
        mixHash(h, params.forceMatrix.data(), params.forceMatrix.size() * sizeof(float));
    }
    return h;
}

void resetParticleLifeSim(ParticleLifeSim& sim, uint64_t nodeId, uint64_t paramKey,
                          const ParticleLifeParams& params, float worldW, float worldH) {
    sim.nodeId = nodeId;
    sim.paramKey = paramKey;
    sim.worldW = std::max(0.05f, worldW);
    sim.worldH = std::max(0.05f, worldH);
    sim.count = std::clamp(params.count, 2, 1600);
    sim.types = std::clamp(params.types, 2, kMaxTypes);
    sim.lastTime = 0.0;
    sim.accumulator = 0.0;
    sim.valid = true;
    const size_t n = static_cast<size_t>(sim.count);
    const size_t typeCount = static_cast<size_t>(sim.types);
    sim.posX.resize(n);
    sim.posY.resize(n);
    sim.velX.assign(n, 0.0f);
    sim.velY.assign(n, 0.0f);
    sim.type.resize(n);
    sim.forces.resize(typeCount * typeCount);
    const uint32_t seed = static_cast<uint32_t>(std::lround(std::max(0.0f, params.seedValue)));
    for (size_t i = 0; i < n; ++i) {
        const uint32_t idx = static_cast<uint32_t>(i);
        sim.posX[i] = hash01(idx, seed, 11u) * sim.worldW;
        sim.posY[i] = hash01(idx, seed, 12u) * sim.worldH;
        const int t = std::clamp(static_cast<int>(hash01(idx, seed, 13u) * sim.types), 0,
                                 sim.types - 1);
        sim.type[i] = static_cast<uint8_t>(t);
    }
    if (params.forceMatrix.size() >= typeCount * typeCount) {
        for (size_t t = 0; t < typeCount * typeCount; ++t)
            sim.forces[t] = std::clamp(params.forceMatrix[t], -1.0f, 1.0f);
    } else {
        for (size_t a = 0; a < typeCount; ++a) {
            for (size_t b = 0; b < typeCount; ++b) {
                const uint32_t idx = static_cast<uint32_t>(a + b * typeCount);
                sim.forces[a + b * typeCount] = hash01(idx, seed, 41u) * 2.0f - 1.0f;
            }
        }
    }
    const int warmup = std::clamp(params.warmupSteps, 0, 240);
    const float dt = std::clamp(params.dt, 0.001f, 0.1f);
    ParticleLifeParams warmParams = params;
    warmParams.dt = dt;
    for (int s = 0; s < warmup; ++s) stepOnce(sim, warmParams, sim.worldW, sim.worldH);
}

void advanceParticleLifeSim(ParticleLifeSim& sim, const ParticleLifeParams& params,
                            float worldW, float worldH, double time) {
    if (!sim.valid) return;
    if (time < sim.lastTime - 0.01 || time - sim.lastTime > 0.5) {
        resetParticleLifeSim(sim, sim.nodeId, sim.paramKey, params, worldW, worldH);
        sim.lastTime = time;
        return;
    }
    const double delta = time - sim.lastTime;
    if (delta <= 0.0) return;
    sim.accumulator += delta * std::max(0.0f, params.timeScale);
    const double dt = std::clamp(static_cast<double>(params.dt), 0.001, 0.1);
    int steps = 0;
    while (sim.accumulator >= dt && steps < kMaxStepsPerAdvance) {
        stepOnce(sim, params, worldW, worldH);
        sim.accumulator -= dt;
        ++steps;
    }
    if (sim.accumulator > dt * kMaxStepsPerAdvance) sim.accumulator = 0.0;
    sim.lastTime = time;
}

void renderParticleLifeImage(QImage& output, const ParticleLifeSim& sim,
                             const ParticleLifeParams& params, int width, int height,
                             double /*time*/) {
    if (width <= 0 || height <= 0) return;
    if (output.isNull() || output.width() != width || output.height() != height ||
        output.format() != QImage::Format_ARGB32_Premultiplied) {
        output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    QColor bg = params.background;
    bg.setAlphaF(std::clamp(params.backgroundOpacity, 0.0f, 1.0f));
    output.fill(bg);
    if (!sim.valid || sim.count <= 0 || sim.posX.size() < static_cast<size_t>(sim.count))
        return;

    const float minDim = static_cast<float>(std::min(width, height));
    const float sizeScale = minDim / 720.0f;
    const float baseRadius = std::max(0.6f, params.pointSize * sizeScale);
    const float opacity = std::clamp(params.opacity, 0.0f, 1.0f);
    const float glow = std::clamp(params.glow, 0.0f, 1.0f);
    const float glowExtent = 1.0f + glow * 2.0f;
    const float outer = std::max(0.8f, baseRadius * glowExtent);
    const float invOuter2 = 1.0f / (outer * outer);

    constexpr int kFalloffSize = 256;
    float falloff[kFalloffSize];
    for (int i = 0; i < kFalloffSize; ++i) {
        const float t2 = static_cast<float>(i) / static_cast<float>(kFalloffSize - 1);
        const float distNorm = std::sqrt(t2);
        const float core = std::max(0.0f, 1.0f - distNorm * glowExtent);
        float intensity = core * core + core * core * core * 0.55f;
        if (glow > 0.0001f) intensity += glow * 0.72f * std::exp(-t2 / 0.3528f);
        falloff[i] = intensity;
    }
    const bool fastAdd = params.additive && params.backgroundOpacity > 0.999f;
    const bool fastAddTransparent = params.additive && params.backgroundOpacity <= 0.001f;
    const float alphaBase = opacity * 255.0f;

    for (int i = 0; i < sim.count; ++i) {
        const size_t si = static_cast<size_t>(i);
        const float sx = (sim.posX[si] / std::max(1e-5f, sim.worldW)) * static_cast<float>(width);
        const float sy = (sim.posY[si] / std::max(1e-5f, sim.worldH)) * static_cast<float>(height);
        const int x0 = std::max(0, static_cast<int>(std::floor(sx - outer)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(sx + outer)));
        const int y0 = std::max(0, static_cast<int>(std::floor(sy - outer)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(sy + outer)));
        if (x0 > x1 || y0 > y1) continue;
        const QColor color = kPalette[sim.type[si] % kMaxTypes];
        const int cr8 = color.red();
        const int cg8 = color.green();
        const int cb8 = color.blue();
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(output.scanLine(y));
            const float dy = static_cast<float>(y) + 0.5f - sy;
            const float dy2 = dy * dy;
            for (int x = x0; x <= x1; ++x) {
                const float dx = static_cast<float>(x) + 0.5f - sx;
                const float t2 = (dx * dx + dy2) * invOuter2;
                if (t2 >= 1.0f) continue;
                const float intensity =
                    falloff[static_cast<size_t>(static_cast<int>(t2 * (kFalloffSize - 1)))];
                if (fastAdd || fastAddTransparent) {
                    int sa = static_cast<int>(alphaBase * intensity);
                    if (sa <= 0) continue;
                    if (sa > 255) sa = 255;
                    const uint32_t px = row[x];
                    int nr = static_cast<int>((px >> 16) & 0xFFu) + ((cr8 * sa) >> 8);
                    int ng = static_cast<int>((px >> 8) & 0xFFu) + ((cg8 * sa) >> 8);
                    int nb = static_cast<int>(px & 0xFFu) + ((cb8 * sa) >> 8);
                    if (nr > 255) nr = 255;
                    if (ng > 255) ng = 255;
                    if (nb > 255) nb = 255;
                    if (fastAdd) {
                        row[x] = static_cast<QRgb>(
                            0xFF000000u | (static_cast<uint32_t>(nr) << 16) |
                            (static_cast<uint32_t>(ng) << 8) | static_cast<uint32_t>(nb));
                    } else {
                        const int na = std::max(std::max(nr, ng), std::max(nb, sa));
                        row[x] = qRgba(nr, ng, nb, na);
                    }
                } else {
                    if (intensity <= 0.002f) continue;
                    blendPixel(row[x], static_cast<float>(cr8), static_cast<float>(cg8),
                               static_cast<float>(cb8), opacity * intensity, params.additive);
                }
            }
        }
    }
}

} // namespace rona::nodes
