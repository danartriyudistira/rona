#include "nodes/modules/visual/particles/particle_pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace rona::nodes {
namespace {

inline uint32_t particleHash(uint32_t index, uint32_t seed, uint32_t channel) {
    uint32_t x = index * 0x9E3779B1u ^ (seed + 0x7F4A7C15u) ^ (channel * 0x85EBCA6Bu);
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

inline float particleRand(uint32_t index, uint32_t seed, uint32_t channel) {
    return static_cast<float>(particleHash(index, seed, channel) & 0xFFFFFFu) /
           16777215.0f;
}

QColor mixParticleColor(const QColor& a, const QColor& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return QColor(static_cast<int>(std::lround(a.red() + (b.red() - a.red()) * t)),
                  static_cast<int>(std::lround(a.green() + (b.green() - a.green()) * t)),
                  static_cast<int>(std::lround(a.blue() + (b.blue() - a.blue()) * t)));
}

} // namespace

void generateParticleState(ParticleState& out, const QString& shape, int count, float radius,
                           float spread, float size, float seedValue,
                           const QImage* texture) {
    out.valid = true;
    out.hasCamera = false;
    out.points.clear();
    count = std::clamp(count, 16, 6000);
    radius = std::clamp(radius, 0.05f, 8.0f);
    spread = std::clamp(spread, 0.0f, 4.0f);
    size = std::clamp(size, 0.05f, 8.0f);
    const uint32_t seed = static_cast<uint32_t>(std::lround(std::max(0.0f, seedValue)));
    out.points.reserve(static_cast<size_t>(count));

    QString dist = shape;
    if (texture && !texture->isNull() && dist == QStringLiteral("texture")) {
        const int tw = texture->width();
        const int th = texture->height();
        const float aspect = static_cast<float>(tw) / static_cast<float>(std::max(1, th));
        const int maxAttempts = count * 8;
        for (int attempt = 0; attempt < maxAttempts &&
                                static_cast<int>(out.points.size()) < count;
             ++attempt) {
            const uint32_t idx = static_cast<uint32_t>(attempt);
            const float u = particleRand(idx, seed, 11u);
            const float v = particleRand(idx, seed, 12u);
            const int sx = std::clamp(static_cast<int>(u * tw), 0, tw - 1);
            const int sy = std::clamp(static_cast<int>(v * th), 0, th - 1);
            const QColor c = texture->pixelColor(sx, sy);
            const float luma = (0.2126f * c.redF() + 0.7152f * c.greenF() +
                                0.0722f * c.blueF()) *
                               c.alphaF();
            if (c.alpha() < 20 || luma < 0.05f) continue;
            ParticlePoint p;
            p.x = (u - 0.5f) * 2.0f * radius * std::max(1.0f, aspect);
            p.y = (0.5f - v) * 2.0f * radius;
            p.z = (particleRand(idx, seed, 13u) - 0.5f) * spread * radius;
            p.vx = (u - 0.5f) * 0.5f;
            p.vy = (0.5f - v) * 0.5f;
            p.vz = (particleRand(idx, seed, 14u) - 0.5f) * 0.5f;
            p.seed = particleRand(idx, seed, 15u);
            p.size = size;
            p.age = 0.5f;
            p.life = 1.0f;
            out.points.push_back(p);
        }
        // Ensure the requested count is always met even for very dark textures.
        while (static_cast<int>(out.points.size()) < count) {
            const uint32_t idx = static_cast<uint32_t>(out.points.size());
            ParticlePoint p;
            const float u = particleRand(idx, seed, 21u);
            const float v = particleRand(idx, seed, 22u);
            p.x = (u - 0.5f) * 2.0f * radius * std::max(1.0f, aspect);
            p.y = (0.5f - v) * 2.0f * radius;
            p.z = (particleRand(idx, seed, 23u) - 0.5f) * spread * radius;
            p.vx = (u - 0.5f) * 0.5f;
            p.vy = (0.5f - v) * 0.5f;
            p.vz = (particleRand(idx, seed, 24u) - 0.5f) * 0.5f;
            p.seed = particleRand(idx, seed, 25u);
            p.size = size;
            p.age = 0.5f;
            p.life = 1.0f;
            out.points.push_back(p);
        }
        return;
    }
    if (dist == QStringLiteral("texture")) dist = QStringLiteral("sphere");

    const float goldenAngle = 2.399963229728653f;
    for (int i = 0; i < count; ++i) {
        const uint32_t idx = static_cast<uint32_t>(i);
        ParticlePoint p;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        const float r1 = particleRand(idx, seed, 1u);
        const float r2 = particleRand(idx, seed, 2u);
        const float r3 = particleRand(idx, seed, 3u);
        const float jitter = spread * 0.22f;
        if (dist == QStringLiteral("sphere_volume")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            y = 1.0f - 2.0f * t;
            const float ring = std::sqrt(std::max(0.0f, 1.0f - y * y));
            const float theta = goldenAngle * static_cast<float>(i) + seedValue;
            const float rr = std::cbrt(std::max(0.0f, r1)) * radius;
            x = std::cos(theta) * ring * rr;
            z = std::sin(theta) * ring * rr;
            y = y * rr;
        } else if (dist == QStringLiteral("box")) {
            x = (r1 * 2.0f - 1.0f) * radius;
            y = (r2 * 2.0f - 1.0f) * radius;
            z = (r3 * 2.0f - 1.0f) * radius;
        } else if (dist == QStringLiteral("disk")) {
            const float theta = r1 * 6.28318530718f;
            const float rr = std::sqrt(r2) * radius;
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (r3 - 0.5f) * spread * 0.12f * radius;
        } else if (dist == QStringLiteral("ring")) {
            const float theta = static_cast<float>(i) / static_cast<float>(count) *
                                    6.28318530718f +
                                (r1 - 0.5f) * spread * 0.2f;
            const float rr = radius * (1.0f + (r2 - 0.5f) * spread * 0.25f);
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (r3 - 0.5f) * spread * 0.2f * radius;
        } else if (dist == QStringLiteral("spiral")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float theta = t * 14.0f * 3.14159265359f + seedValue;
            const float rr = radius * (0.08f + 0.92f * t);
            x = std::cos(theta) * rr;
            y = std::sin(theta) * rr;
            z = (t - 0.5f) * radius * 0.9f;
        } else if (dist == QStringLiteral("helix")) {
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float theta = t * 6.0f * 6.28318530718f + seedValue;
            x = std::cos(theta) * radius;
            z = std::sin(theta) * radius;
            y = (t - 0.5f) * radius * 2.4f;
        } else if (dist == QStringLiteral("grid")) {
            const int n = std::max(2, static_cast<int>(std::ceil(std::cbrt(
                                          static_cast<double>(count)))));
            const int ix = i % n;
            const int iy = (i / n) % n;
            const int iz = (i / (n * n)) % n;
            const float inv = 1.0f / static_cast<float>(std::max(1, n - 1));
            x = (static_cast<float>(ix) * inv - 0.5f) * 2.0f * radius;
            y = (static_cast<float>(iy) * inv - 0.5f) * 2.0f * radius;
            z = (static_cast<float>(iz) * inv - 0.5f) * 2.0f * radius;
        } else {
            // Fibonacci sphere surface (default, compact & evenly distributed).
            const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float sy = 1.0f - 2.0f * t;
            const float ring = std::sqrt(std::max(0.0f, 1.0f - sy * sy));
            const float theta = goldenAngle * static_cast<float>(i) + seedValue;
            x = std::cos(theta) * ring * radius;
            y = sy * radius;
            z = std::sin(theta) * ring * radius;
        }
        x += (r1 - 0.5f) * jitter;
        y += (r2 - 0.5f) * jitter;
        z += (r3 - 0.5f) * jitter;
        p.x = x;
        p.y = y;
        p.z = z;
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len > 1e-4f) {
            p.vx = x / len;
            p.vy = y / len;
            p.vz = z / len;
        } else {
            p.vx = r1 - 0.5f;
            p.vy = r2 - 0.5f;
            p.vz = r3 - 0.5f;
        }
        p.seed = particleRand(idx, seed, 5u);
        p.size = size;
        p.age = 0.5f;
        p.life = 1.0f;
        out.points.push_back(p);
    }
}

void simulateParticleState(ParticleState& out, const ParticleState* in, double time,
                           float lifetime, float speed, float spread, float gravity,
                           float turbulence, float turbScale, float air, float swirl,
                           float timeScale, float seedValue, float sizeScale) {
    out = ParticleState{};
    out.valid = true;
    if (in && in->valid) {
        out.hasCamera = in->hasCamera;
        out.camera = in->camera;
    }
    if (!in || !in->valid || in->points.empty()) return;
    lifetime = std::max(0.05f, lifetime);
    turbScale = std::max(0.01f, turbScale);
    const uint32_t seed = static_cast<uint32_t>(std::lround(std::max(0.0f, seedValue)));
    const float t = static_cast<float>(time * static_cast<double>(timeScale));
    out.points.resize(in->points.size());
    for (size_t i = 0; i < in->points.size(); ++i) {
        const ParticlePoint& src = in->points[i];
        const uint32_t idx = static_cast<uint32_t>(i);
        const float phase = particleRand(idx, seed, 31u) * lifetime;
        float age = std::fmod(t + phase, lifetime);
        if (age < 0.0f) age += lifetime;
        const float ageN = age / lifetime;

        const float rx = particleRand(idx, seed, 32u) * 2.0f - 1.0f;
        const float ry = particleRand(idx, seed, 33u) * 2.0f - 1.0f;
        const float rz = particleRand(idx, seed, 34u) * 2.0f - 1.0f;
        const float amp = speed * (0.45f + particleRand(idx, seed, 35u) * 0.85f);
        float vx = src.vx * amp + rx * spread * speed;
        float vy = src.vy * amp + ry * spread * speed;
        float vz = src.vz * amp + rz * spread * speed;

        const float damp = air > 0.001f ? (1.0f - std::exp(-air * age)) / air : age;
        float px = src.x + vx * damp;
        float py = src.y + vy * damp;
        float pz = src.z + vz * damp;
        py -= 0.5f * gravity * age * age;

        if (turbulence > 0.0001f) {
            const float f = turbScale * 2.2f;
            const float ox = particleRand(idx, seed, 36u) * 6.2831853f;
            const float oy = particleRand(idx, seed, 37u) * 6.2831853f;
            const float oz = particleRand(idx, seed, 38u) * 6.2831853f;
            const float ph = age * f;
            const float tx = std::sin(ph + ox) + 0.55f * std::sin(ph * 2.17f + oy);
            const float ty = std::sin(ph * 1.13f + oy) + 0.55f * std::cos(ph * 2.41f + oz);
            const float tz = std::sin(ph * 0.87f + oz) + 0.55f * std::cos(ph * 1.93f + ox);
            const float amount = turbulence * age * 0.34f;
            px += tx * amount;
            py += ty * amount;
            pz += tz * amount;
        }
        if (swirl > 0.0001f) {
            const float angle = swirl * age * 1.15f;
            const float cs = std::cos(angle), sn = std::sin(angle);
            const float dx = px - src.x;
            const float dz = pz - src.z;
            px = src.x + dx * cs - dz * sn;
            pz = src.z + dx * sn + dz * cs;
        }
        ParticlePoint& dst = out.points[i];
        dst.x = px;
        dst.y = py;
        dst.z = pz;
        dst.vx = vx;
        dst.vy = vy;
        dst.vz = vz;
        dst.age = age;
        dst.life = lifetime;
        dst.seed = src.seed;
        dst.size = src.size * sizeScale;
        (void)ageN;
    }
}

ParticleState applyOrbitCameraState(const ParticleState* in, double time, float yaw, float pitch,
                                    float roll, float distance, float fov, float zoom,
                                    float autoOrbit, float targetX, float targetY, float targetZ) {
    ParticleState out;
    if (in && in->valid) {
        out = *in;
    }
    out.valid = true;
    out.hasCamera = true;
    OrbitCameraState& cam = out.camera;
    cam.valid = true;
    cam.yaw = yaw + autoOrbit * static_cast<float>(time);
    cam.pitch = std::clamp(pitch, -85.0f, 85.0f);
    cam.roll = roll;
    cam.distance = std::clamp(distance, 0.2f, 40.0f);
    cam.fov = std::clamp(fov, 10.0f, 150.0f);
    cam.zoom = std::clamp(zoom, 0.05f, 8.0f);
    cam.targetX = targetX;
    cam.targetY = targetY;
    cam.targetZ = targetZ;
    return out;
}
void renderParticleImage(QImage& output, const ParticleState& state, OrbitCameraState cam,
                         const QImage* sprite, const QImage* gradient,
                         const ParticleRenderParams& p, double time) {
    const int width = p.width;
    const int height = p.height;
    if (width <= 0 || height <= 0) return;
    if (output.isNull() || output.width() != width || output.height() != height ||
        output.format() != QImage::Format_ARGB32_Premultiplied) {
        output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    QColor bg = p.background;
    bg.setAlphaF(std::clamp(p.backgroundAlpha, 0.0f, 1.0f));
    output.fill(bg);
    if (!state.valid || state.points.empty()) return;

    // 64-entry lifetime colour ramp. A wired Gradient texture acts as the ramp source.
    std::array<QRgb, 64> ramp{};
    if (gradient && !gradient->isNull() && gradient->width() > 0 && gradient->height() > 0) {
        const int gy = gradient->height() / 2;
        for (int i = 0; i < 64; ++i) {
            const int gx = std::clamp(static_cast<int>(std::lround(
                                          static_cast<double>(i) / 63.0 * (gradient->width() - 1))),
                                      0, gradient->width() - 1);
            ramp[static_cast<size_t>(i)] = gradient->pixelColor(gx, gy).rgb();
        }
    } else {
        for (int i = 0; i < 64; ++i) {
            const float t = static_cast<float>(i) / 63.0f;
            const QColor c = t < 0.5f ? mixParticleColor(p.colorA, p.colorB, t * 2.0f)
                                      : mixParticleColor(p.colorB, p.colorC, (t - 0.5f) * 2.0f);
            ramp[static_cast<size_t>(i)] = c.rgb();
        }
    }

    const float minDim = static_cast<float>(std::min(width, height));
    const float cx = width * 0.5f;
    const float cy = height * 0.5f;
    const float yaw = cam.yaw * 0.01745329252f;
    const float pitch = std::clamp(cam.pitch, -85.0f, 85.0f) * 0.01745329252f;
    const float roll = cam.roll * 0.01745329252f;
    const float cyw = std::cos(yaw), syw = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float dist = std::clamp(cam.distance, 0.2f, 40.0f);
    const float fovRad = std::clamp(cam.fov, 10.0f, 150.0f) * 0.01745329252f;
    const float focal = (0.5f * minDim / std::tan(fovRad * 0.5f)) * cam.zoom;
    const float sizeScale = minDim / 720.0f;
    const float globalOpacity = std::clamp(p.opacity, 0.0f, 1.0f);
    const float glow = std::clamp(p.glow, 0.0f, 1.0f);
    const float sizeOverLife = std::clamp(p.sizeOverLife, -1.0f, 1.0f);
    const float lifetimeFade = std::clamp(p.lifetimeFade, 0.0f, 1.0f);
    const float depthFade = std::clamp(p.depthFade, 0.0f, 1.0f);
    const float framesF = std::clamp(p.frames, 1.0f, 16.0f);
    const int frameCount = std::clamp(static_cast<int>(std::lround(framesF)), 1, 16);

    struct ProjectedPoint {
        float x = 0.0f, y = 0.0f, z = 0.0f, r = 1.0f, age = 0.5f;
        QRgb rgb = 0;
    };
    std::vector<ProjectedPoint> projected;
    projected.reserve(state.points.size());
    for (const ParticlePoint& pt : state.points) {
        float x = pt.x - cam.targetX;
        float y = pt.y - cam.targetY;
        float z = pt.z - cam.targetZ;
        const float x1 = x * cyw - z * syw;
        const float z1 = x * syw + z * cyw;
        const float y2 = y * cp - z1 * sp;
        const float z2 = y * sp + z1 * cp;
        const float x3 = x1 * cr - y2 * sr;
        const float y3 = x1 * sr + y2 * cr;
        const float zc = z2 + dist;
        if (zc < 0.12f) continue;
        const float scale = focal / zc;
        const float ageN = pt.life > 1e-5f ? std::clamp(pt.age / pt.life, 0.0f, 1.0f) : 0.5f;
        float sizeFactor = 1.0f + sizeOverLife * (ageN - 0.15f);
        sizeFactor = std::clamp(sizeFactor, 0.1f, 2.5f);
        const float rr = std::max(0.45f, p.size * pt.size * cam.zoom *
                                            (dist / std::max(0.5f, zc)) * sizeScale *
                                            sizeFactor);
        ProjectedPoint pp;
        pp.x = cx + x3 * scale;
        pp.y = cy - y3 * scale;
        pp.z = zc;
        pp.r = rr;
        pp.age = ageN;
        pp.rgb = ramp[static_cast<size_t>(std::clamp(static_cast<int>(ageN * 63.0f), 0, 63))];
        const float margin = rr * 2.8f + 2.0f;
        if (pp.x < -margin || pp.x > width + margin || pp.y < -margin ||
            pp.y > height + margin)
            continue;
        projected.push_back(pp);
    }
    if (projected.empty()) return;
    if (p.depthSort || !p.additive) {
        std::stable_sort(projected.begin(), projected.end(),
                         [](const ProjectedPoint& a, const ProjectedPoint& b) {
                             return a.z > b.z;
                         });
    }

    const QImage* spriteImg = (p.useSprite && sprite && !sprite->isNull() &&
                               sprite->width() > 0 && sprite->height() > 0)
                                  ? sprite
                                  : nullptr;

    // Radial falloff lookup: intensity depends only on (distance / outer)^2, so the sqrt
    // and exp are evaluated 256 times per frame instead of once per covered pixel.
    constexpr int kFalloffSize = 256;
    std::array<float, kFalloffSize> falloff{};
    const float glowExtent = 1.0f + glow * 2.0f;
    for (int i = 0; i < kFalloffSize; ++i) {
        const float t2 = static_cast<float>(i) / static_cast<float>(kFalloffSize - 1);
        const float distNorm = std::sqrt(t2);
        const float core = std::max(0.0f, 1.0f - distNorm * glowExtent);
        float intensity = core * core + core * core * core * 0.55f;
        if (glow > 0.0001f) intensity += glow * 0.72f * std::exp(-t2 / 0.3528f);
        falloff[static_cast<size_t>(i)] = intensity;
    }
    const int spriteFrameW =
        spriteImg ? std::max(1, spriteImg->width() / frameCount) : 0;

    auto blendPixel = [&](QRgb& dst, float r, float g, float b, float a) {
        if (a <= 0.0001f) return;
        a = std::min(a, 1.0f);
        const int sr8 = static_cast<int>(std::clamp(r * a, 0.0f, 255.0f));
        const int sg8 = static_cast<int>(std::clamp(g * a, 0.0f, 255.0f));
        const int sb8 = static_cast<int>(std::clamp(b * a, 0.0f, 255.0f));
        int dr = qRed(dst), dg = qGreen(dst), db = qBlue(dst), da = qAlpha(dst);
        if (p.additive) {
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
    };

    for (const ProjectedPoint& pp : projected) {
        const float ageN = pp.age;
        float fade = 1.0f;
        if (lifetimeFade > 0.0001f) {
            const float fadeIn = std::clamp(ageN / 0.08f, 0.0f, 1.0f);
            const float fadeOut = std::clamp((1.0f - ageN) / 0.35f, 0.0f, 1.0f);
            fade = 1.0f - lifetimeFade * (1.0f - std::min(fadeIn, fadeOut));
        }
        const float depthFactor =
            1.0f - depthFade * 0.45f * std::max(0.0f, pp.z / std::max(0.3f, dist) - 0.65f);
        const float alpha = globalOpacity * fade * std::clamp(depthFactor, 0.2f, 1.0f);
        if (alpha <= 0.001f) continue;
        const int cr8 = qRed(pp.rgb), cg8 = qGreen(pp.rgb), cb8 = qBlue(pp.rgb);

        if (spriteImg) {
            const float half = std::max(1.0f, pp.r * 2.6f);
            const int x0 = std::max(0, static_cast<int>(std::floor(pp.x - half)));
            const int x1 = std::min(width - 1, static_cast<int>(std::ceil(pp.x + half)));
            const int y0 = std::max(0, static_cast<int>(std::floor(pp.y - half)));
            const int y1 = std::min(height - 1, static_cast<int>(std::ceil(pp.y + half)));
            const int frame = std::clamp(static_cast<int>(ageN * frameCount), 0,
                                         frameCount - 1);
            const int sxBase = frame * spriteFrameW;
            const float invSpan = 0.5f / half;
            for (int y = y0; y <= y1; ++y) {
                QRgb* row = reinterpret_cast<QRgb*>(output.scanLine(y));
                const float v = (static_cast<float>(y) + 0.5f - pp.y) * invSpan + 0.5f;
                if (v < 0.0f || v > 1.0f) continue;
                const int sy = std::clamp(static_cast<int>(v * (spriteImg->height() - 1)),
                                          0, spriteImg->height() - 1);
                const QRgb* srow = spriteImg->format() == QImage::Format_ARGB32_Premultiplied
                                       ? reinterpret_cast<const QRgb*>(
                                             spriteImg->constScanLine(sy))
                                       : nullptr;
                for (int x = x0; x <= x1; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f - pp.x) * invSpan + 0.5f;
                    if (u < 0.0f || u > 1.0f) continue;
                    const int sx = sxBase + std::clamp(static_cast<int>(u * (spriteFrameW - 1)),
                                                       0, spriteFrameW - 1);
                    QRgb sp = srow ? srow[sx] : spriteImg->pixel(sx, sy);
                    const int sa = qAlpha(sp);
                    if (sa <= 0) continue;
                    const QRgb un = srow ? qUnpremultiply(sp) : sp;
                    const float sr = static_cast<float>(qRed(un)) / 255.0f;
                    const float sg = static_cast<float>(qGreen(un)) / 255.0f;
                    const float sb = static_cast<float>(qBlue(un)) / 255.0f;
                    blendPixel(row[x], cr8 * sr, cg8 * sg, cb8 * sb,
                               alpha * static_cast<float>(sa) / 255.0f);
                }
            }
            continue;
        }

        const float outer = std::max(0.8f, pp.r * glowExtent);
        const float invOuter2 = 1.0f / (outer * outer);
        const bool fastAdd = p.additive && p.backgroundAlpha > 0.999f;
        const float alpha255 = alpha * 255.0f;
        const int x0 = std::max(0, static_cast<int>(std::floor(pp.x - outer)));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(pp.x + outer)));
        const int y0 = std::max(0, static_cast<int>(std::floor(pp.y - outer)));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(pp.y + outer)));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(output.scanLine(y));
            const float dy = static_cast<float>(y) + 0.5f - pp.y;
            const float dy2 = dy * dy;
            if (fastAdd) {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = static_cast<float>(x) + 0.5f - pp.x;
                    const float t2 = (dx * dx + dy2) * invOuter2;
                    if (t2 >= 1.0f) continue;
                    const float intensity =
                        falloff[static_cast<size_t>(static_cast<int>(t2 * (kFalloffSize - 1)))];
                    int sa = static_cast<int>(alpha255 * intensity);
                    if (sa <= 0) continue;
                    if (sa > 255) sa = 255;
                    const uint32_t px = row[x];
                    int nr = static_cast<int>((px >> 16) & 0xFFu) + ((cr8 * sa) >> 8);
                    int ng = static_cast<int>((px >> 8) & 0xFFu) + ((cg8 * sa) >> 8);
                    int nb = static_cast<int>(px & 0xFFu) + ((cb8 * sa) >> 8);
                    if (nr > 255) nr = 255;
                    if (ng > 255) ng = 255;
                    if (nb > 255) nb = 255;
                    row[x] = static_cast<QRgb>(0xFF000000u | (static_cast<uint32_t>(nr) << 16) |
                                               (static_cast<uint32_t>(ng) << 8) |
                                               static_cast<uint32_t>(nb));
                }
            } else {
                for (int x = x0; x <= x1; ++x) {
                    const float dx = static_cast<float>(x) + 0.5f - pp.x;
                    const float t2 = (dx * dx + dy2) * invOuter2;
                    if (t2 >= 1.0f) continue;
                    const float intensity =
                        falloff[static_cast<size_t>(static_cast<int>(t2 * (kFalloffSize - 1)))];
                    if (intensity <= 0.002f) continue;
                    blendPixel(row[x], cr8, cg8, cb8, alpha * intensity);
                }
            }
        }
    }
    (void)time;
}


} // namespace rona::nodes
