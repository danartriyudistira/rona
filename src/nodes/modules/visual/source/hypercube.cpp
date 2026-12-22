#include "nodes/modules/visual/source/hypercube.h"

#include <QPainter>
#include <QPolygonF>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace rona::render {
namespace {

constexpr float kPi = 3.14159265358979f;

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

/// The 16 vertices and 24 quads of a tesseract, matching the TouchDesigner component's
/// points/primitives tables.
std::array<Vec4, 16> tesseractVertices() {
    std::array<Vec4, 16> vertices{};
    for (int i = 0; i < 16; ++i) {
        vertices[static_cast<size_t>(i)] = Vec4{(i & 1) ? 0.5f : -0.5f,
                                                (i & 2) ? 0.5f : -0.5f,
                                                (i & 4) ? 0.5f : -0.5f,
                                                (i & 8) ? 0.5f : -0.5f};
    }
    return vertices;
}

constexpr int kQuadCount = 24;
constexpr int kQuads[kQuadCount][4] = {
    {0, 1, 3, 2},   {0, 2, 6, 4},   {4, 5, 7, 6},   {1, 3, 7, 5},   {0, 1, 5, 4},
    {2, 3, 7, 6},   {8, 9, 11, 10}, {12, 13, 15, 14}, {8, 10, 14, 12}, {9, 11, 15, 13},
    {2, 3, 11, 10}, {0, 1, 9, 8},   {4, 6, 14, 12}, {5, 7, 15, 13}, {4, 5, 13, 12},
    {6, 7, 15, 14}, {0, 4, 12, 8},  {2, 6, 14, 10}, {1, 5, 13, 9},  {3, 7, 15, 11},
    {10, 11, 15, 14}, {8, 9, 13, 12}, {0, 2, 10, 8}, {1, 3, 11, 9}};

void rotatePlane(float& a, float& b, float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float na = a * c - b * s;
    const float nb = a * s + b * c;
    a = na;
    b = nb;
}

Vec4 rotate4d(Vec4 p, float xw, float yw, float zw) {
    rotatePlane(p.x, p.w, xw);
    rotatePlane(p.y, p.w, yw);
    rotatePlane(p.z, p.w, zw);
    return p;
}

Vec4 rotate3d(Vec4 p, float x, float y, float z) {
    rotatePlane(p.y, p.z, x);
    rotatePlane(p.x, p.z, y);
    rotatePlane(p.x, p.y, z);
    return p;
}

struct ScreenVertex {
    QPointF screen;
    float depth = 0.0f;  ///< camera-space z, larger is closer
    float alpha = 1.0f;  ///< depth fade
    float scale = 1.0f;  ///< projected size multiplier for dots
};

} // namespace

QImage renderHyperCube(const HyperCubeSettings& settings, double time, double beat,
                       int width, int height, QImage* reuseTarget) {
    width = std::clamp(width, 16, 4096);
    height = std::clamp(height, 16, 4096);
    QImage localFrame;
    QImage& frame = reuseTarget ? *reuseTarget : localFrame;
    if (frame.isNull() || frame.width() != width || frame.height() != height ||
        frame.format() != QImage::Format_ARGB32_Premultiplied || !frame.isDetached()) {
        frame = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    }
    const float backdropAlpha = std::clamp(settings.backdropOpacity, 0.0f, 1.0f);
    if (backdropAlpha > 0.002f) {
        QColor fill = settings.backdrop;
        fill.setAlphaF(backdropAlpha);
        frame.fill(fill);
    } else {
        std::memset(frame.bits(), 0, static_cast<size_t>(frame.sizeInBytes()));
    }

    const double t = settings.bpmSync ? beat * 0.25 * settings.speed
                                      : time * static_cast<double>(settings.speed);
    const float spin = static_cast<float>(t) * 24.0f;  // degrees per second * speed

    const float xw = (settings.hyperX + spin * 1.25f) * kPi / 180.0f;
    const float yw = (settings.hyperY + spin * 0.9f) * kPi / 180.0f;
    const float zw = (settings.hyperZ + spin * 1.6f) * kPi / 180.0f;
    const float ax = (settings.rot3dX + spin * 0.55f) * kPi / 180.0f;
    const float ay = (settings.rot3dY + spin * 0.4f) * kPi / 180.0f;
    const float az = (settings.rot3dZ + spin * 0.25f) * kPi / 180.0f;

    const float distance = std::max(1.0f, settings.distance);
    const float camZ = distance + 1.6f;
    const float unit = static_cast<float>(std::min(width, height)) * 0.55f *
                       std::max(0.05f, settings.scale / 100.0f);
    const QPointF center(width * 0.5, height * 0.5);

    const std::array<Vec4, 16> base = tesseractVertices();
    std::array<ScreenVertex, 16> projected{};
    for (size_t i = 0; i < base.size(); ++i) {
        Vec4 p = rotate4d(base[i], xw, yw, zw);
        // 4D perspective, then the 3D camera projection.
        const float k4 = distance / std::max(0.15f, distance - p.w);
        Vec4 q{p.x * k4, p.y * k4, p.z * k4, p.w};
        q = rotate3d(q, ax, ay, az);
        const float k3 = camZ / std::max(0.2f, camZ - q.z);
        ScreenVertex vertex;
        vertex.screen = center + QPointF(q.x * k3 * unit, -q.y * k3 * unit);
        vertex.depth = q.z;
        // Closer faces read stronger, matching the translucent phong look.
        vertex.alpha = std::clamp(0.55f + q.z * 0.55f, 0.18f, 1.0f);
        vertex.scale = k3;
        projected[i] = vertex;
    }

    QPainter painter(&frame);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor color = settings.color;
    const float lineWidth =
        std::max(0.2f, settings.lineWidth * static_cast<float>(height) / 720.0f);

    // Faces, back to front.
    if (settings.faces) {
        std::array<std::pair<float, int>, kQuadCount> order{};
        for (int q = 0; q < kQuadCount; ++q) {
            float depth = 0.0f;
            for (int k = 0; k < 4; ++k)
                depth += projected[static_cast<size_t>(kQuads[q][k])].depth;
            order[static_cast<size_t>(q)] = {depth * 0.25f, q};
        }
        std::sort(order.begin(), order.end());
        for (const auto& [depth, index] : order) {
            QPolygonF polygon;
            polygon.reserve(4);
            float alpha = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const ScreenVertex& vertex = projected[static_cast<size_t>(kQuads[index][k])];
                polygon << vertex.screen;
                alpha += vertex.alpha;
            }
            alpha /= 4.0f;
            QColor fill = color;
            fill.setAlphaF(std::clamp(alpha * settings.faceAlpha, 0.0f, 1.0f));
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawPolygon(polygon);
        }
    }

    // Edges: unique vertex pairs from the quads, so the tesseract reads as a wireframe.
    if (settings.edges) {
        static const std::vector<std::pair<int, int>> kBaseEdges = [] {
            QSet<quint64> seen;
            std::vector<std::pair<int, int>> list;
            list.reserve(32);
            for (int q = 0; q < kQuadCount; ++q) {
                for (int k = 0; k < 4; ++k) {
                    int a = kQuads[q][k];
                    int b = kQuads[q][(k + 1) % 4];
                    if (a > b) std::swap(a, b);
                    const quint64 key = (static_cast<quint64>(a) << 32) | static_cast<quint64>(b);
                    if (seen.contains(key)) continue;
                    seen.insert(key);
                    list.emplace_back(a, b);
                }
            }
            return list;
        }();
        std::array<std::pair<int, int>, 32> edges{};
        const size_t edgeCount = std::min<size_t>(kBaseEdges.size(), edges.size());
        std::copy_n(kBaseEdges.begin(), edgeCount, edges.begin());
        std::sort(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(edgeCount),
                  [&](const auto& lhs, const auto& rhs) {
                      const float la = projected[static_cast<size_t>(lhs.first)].depth +
                                       projected[static_cast<size_t>(lhs.second)].depth;
                      const float lb = projected[static_cast<size_t>(rhs.first)].depth +
                                       projected[static_cast<size_t>(rhs.second)].depth;
                      return la < lb;
                  });
        const float glow = std::clamp(settings.glow, 0.0f, 1.0f);
        for (size_t ei = 0; ei < edgeCount; ++ei) {
            const auto& [a, b] = edges[ei];
            const ScreenVertex& va = projected[static_cast<size_t>(a)];
            const ScreenVertex& vb = projected[static_cast<size_t>(b)];
            const float alpha = (va.alpha + vb.alpha) * 0.5f;
            if (glow > 0.01f) {
                QColor halo = color;
                halo.setAlphaF(std::clamp(alpha * glow * 0.22f, 0.0f, 1.0f));
                painter.setPen(QPen(halo, lineWidth * 3.4f, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(va.screen, vb.screen);
            }
            // The wireframe is the signature of the tesseract, so it reads a little
            // brighter than the translucent faces behind it.
            QColor line = color.lighter(125);
            line.setAlphaF(std::clamp(alpha, 0.0f, 1.0f));
            painter.setPen(QPen(line, lineWidth, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(va.screen, vb.screen);
        }
    }

    if (settings.dots) {
        for (const ScreenVertex& vertex : projected) {
            QColor dot = color;
            dot.setAlphaF(std::clamp(vertex.alpha, 0.0f, 1.0f));
            painter.setPen(Qt::NoPen);
            painter.setBrush(dot);
            const float radius = std::max(1.2f, lineWidth * 1.5f * vertex.scale);
            painter.drawEllipse(vertex.screen, radius, radius);
        }
    }

    painter.end();
    return frame;
}

} // namespace rona::render
