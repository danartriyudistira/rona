#include "stage_mapping/compositor.h"
#include "stage_mapping/defaults.h"
#include "stage_mapping/soft_edge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

namespace rona::stage {
namespace {

namespace d = rona::stage::defaults;

struct ColorF {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
};

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

ColorF sampleBilinear(const Image& img, float u, float v) {
    if (!img.valid()) return {};
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return {};
    const float fx = u * static_cast<float>(img.width) - 0.5f;
    const float fy = v * static_cast<float>(img.height) - 0.5f;
    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, img.width - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, img.height - 1);
    const int x1 = std::min(x0 + 1, img.width - 1);
    const int y1 = std::min(y0 + 1, img.height - 1);
    const float tx = clamp01(fx - std::floor(fx));
    const float ty = clamp01(fy - std::floor(fy));
    auto texel = [&](int x, int y) {
        const size_t i = (static_cast<size_t>(y) * img.width + x) * 4;
        return std::array<float, 4>{img.rgba[i] / 255.0f, img.rgba[i + 1] / 255.0f,
                                    img.rgba[i + 2] / 255.0f, img.rgba[i + 3] / 255.0f};
    };
    const auto c00 = texel(x0, y0);
    const auto c10 = texel(x1, y0);
    const auto c01 = texel(x0, y1);
    const auto c11 = texel(x1, y1);
    ColorF out;
    auto mix = [&](int ch) {
        const float top = c00[static_cast<size_t>(ch)] * (1.0f - tx) +
                          c10[static_cast<size_t>(ch)] * tx;
        const float bottom = c01[static_cast<size_t>(ch)] * (1.0f - tx) +
                             c11[static_cast<size_t>(ch)] * tx;
        return top * (1.0f - ty) + bottom * ty;
    };
    out.r = mix(0);
    out.g = mix(1);
    out.b = mix(2);
    out.a = mix(3);
    return out;
}

ColorF readPixel(const Image& img, int x, int y) {
    if (!img.valid() || x < 0 || y < 0 || x >= img.width || y >= img.height) return {};
    const size_t i = (static_cast<size_t>(y) * img.width + x) * 4;
    return ColorF{img.rgba[i] / 255.0f, img.rgba[i + 1] / 255.0f, img.rgba[i + 2] / 255.0f,
                  img.rgba[i + 3] / 255.0f};
}

void writePixel(Image& img, int x, int y, const ColorF& c) {
    if (!img.valid() || x < 0 || y < 0 || x >= img.width || y >= img.height) return;
    const size_t i = (static_cast<size_t>(y) * img.width + x) * 4;
    img.rgba[i] = static_cast<uint8_t>(std::lround(clamp01(c.r) * 255.0f));
    img.rgba[i + 1] = static_cast<uint8_t>(std::lround(clamp01(c.g) * 255.0f));
    img.rgba[i + 2] = static_cast<uint8_t>(std::lround(clamp01(c.b) * 255.0f));
    img.rgba[i + 3] = static_cast<uint8_t>(std::lround(clamp01(c.a) * 255.0f));
}

void blendPixel(Image& img, int x, int y, const ColorF& src, BlendMode mode, bool overBlack) {
    if (!img.valid() || x < 0 || y < 0 || x >= img.width || y >= img.height) return;
    const size_t i = (static_cast<size_t>(y) * img.width + x) * 4;
    ColorF dst = overBlack
                     ? ColorF{0.0f, 0.0f, 0.0f, 1.0f}
                     : ColorF{img.rgba[i] / 255.0f, img.rgba[i + 1] / 255.0f,
                              img.rgba[i + 2] / 255.0f, img.rgba[i + 3] / 255.0f};
    const float a = clamp01(src.a);
    if (a <= 0.0f) {
        if (overBlack) writePixel(img, x, y, dst);
        return;
    }
    ColorF out;
    switch (mode) {
    case BlendMode::Add:
        out.r = dst.r + src.r * a;
        out.g = dst.g + src.g * a;
        out.b = dst.b + src.b * a;
        break;
    case BlendMode::Multiply:
        out.r = dst.r * (1.0f - a) + dst.r * src.r * a;
        out.g = dst.g * (1.0f - a) + dst.g * src.g * a;
        out.b = dst.b * (1.0f - a) + dst.b * src.b * a;
        break;
    case BlendMode::Screen:
        out.r = dst.r * (1.0f - a) + (1.0f - (1.0f - dst.r) * (1.0f - src.r)) * a;
        out.g = dst.g * (1.0f - a) + (1.0f - (1.0f - dst.g) * (1.0f - src.g)) * a;
        out.b = dst.b * (1.0f - a) + (1.0f - (1.0f - dst.b) * (1.0f - src.b)) * a;
        break;
    case BlendMode::Normal:
    default:
        out.r = src.r * a + dst.r * (1.0f - a);
        out.g = src.g * a + dst.g * (1.0f - a);
        out.b = src.b * a + dst.b * (1.0f - a);
        break;
    }
    out.a = dst.a;
    writePixel(img, x, y, out);
}

void compositeStageLayer(Image& canvas, const LayerDef& layer, const Image& frame) {
    if (!frame.valid() || !layer.visible || layer.opacity <= 0.0f) return;
    const float cw = static_cast<float>(canvas.width);
    const float ch = static_cast<float>(canvas.height);
    const float dx = layer.dest.x * cw;
    const float dy = layer.dest.y * ch;
    const float dw = layer.dest.w * cw;
    const float dh = layer.dest.h * ch;
    if (dw <= 0.0f || dh <= 0.0f) return;
    const float cx = dx + dw * 0.5f;
    const float cy = dy + dh * 0.5f;
    const float rot = layer.rotationDeg * 3.14159265358979323846f / 180.0f;
    const float cosR = std::cos(rot);
    const float sinR = std::sin(rot);

    int minX = static_cast<int>(std::floor(dx));
    int maxX = static_cast<int>(std::ceil(dx + dw));
    int minY = static_cast<int>(std::floor(dy));
    int maxY = static_cast<int>(std::ceil(dy + dh));
    if (layer.rotationDeg != 0.0f) {
        const float rx = std::abs(dw * 0.5f * cosR) + std::abs(dh * 0.5f * sinR);
        const float ry = std::abs(dw * 0.5f * sinR) + std::abs(dh * 0.5f * cosR);
        minX = static_cast<int>(std::floor(cx - rx));
        maxX = static_cast<int>(std::ceil(cx + rx));
        minY = static_cast<int>(std::floor(cy - ry));
        maxY = static_cast<int>(std::ceil(cy + ry));
    }
    minX = std::clamp(minX, 0, canvas.width - 1);
    maxX = std::clamp(maxX, 0, canvas.width - 1);
    minY = std::clamp(minY, 0, canvas.height - 1);
    maxY = std::clamp(maxY, 0, canvas.height - 1);
    const float visibleW = std::max(d::kMinVisibleFraction,
                                    1.0f - layer.crop.left - layer.crop.right);
    const float visibleH = std::max(d::kMinVisibleFraction,
                                    1.0f - layer.crop.top - layer.crop.bottom);
    const float opacity = clamp01(layer.opacity);
    for (int y = minY; y <= maxY; ++y) {
        const float py = static_cast<float>(y) + 0.5f - cy;
        for (int x = minX; x <= maxX; ++x) {
            const float px = static_cast<float>(x) + 0.5f - cx;
            float lx, ly;
            if (rot != 0.0f) {
                lx = px * cosR + py * sinR + dw * 0.5f;
                ly = -px * sinR + py * cosR + dh * 0.5f;
            } else {
                lx = (static_cast<float>(x) + 0.5f) - dx;
                ly = (static_cast<float>(y) + 0.5f) - dy;
            }
            if (lx < 0.0f || ly < 0.0f || lx >= dw || ly >= dh) continue;
            float u = lx / dw;
            float v = ly / dh;
            if (layer.flipH) u = 1.0f - u;
            if (layer.flipV) v = 1.0f - v;
            u = layer.crop.left + u * visibleW;
            v = layer.crop.top + v * visibleH;
            ColorF src = sampleBilinear(frame, u, v);
            src.a *= opacity;
            blendPixel(canvas, x, y, src, layer.blend, false);
        }
    }
}

float edgeBlendFactor(const EdgeBlend& blend, const SoftEdgeWidths& widths, float u, float v) {
    // Paul Bourke ramp (openVJ/Resolume Soft Edge); Power/Luminance shape the curve so
    // two overlapping slices sum to 1 at luminance 0.5.
    const float power =
        std::clamp(blend.power, d::kMinEdgeBlendPower, d::kMaxEdgeBlendPower);
    const float luminance = clamp01(blend.luminance);
    float factor = 1.0f;
    if (widths.left > 0.0f) factor *= softEdgeRamp(u / widths.left, power, luminance);
    if (widths.right > 0.0f) factor *= softEdgeRamp((1.0f - u) / widths.right, power, luminance);
    if (widths.top > 0.0f) factor *= softEdgeRamp(v / widths.top, power, luminance);
    if (widths.bottom > 0.0f)
        factor *= softEdgeRamp((1.0f - v) / widths.bottom, power, luminance);
    if (factor >= 0.999f) return 1.0f;
    factor = std::pow(clamp01(factor), 1.0f / std::clamp(blend.gamma, d::kMinGamma, d::kMaxGamma));
    return clamp01(factor);
}

Point2f bilinearPoints(const Point2f& topLeft, const Point2f& topRight,
                       const Point2f& bottomRight, const Point2f& bottomLeft, float u,
                       float v) {
    auto lerp = [](const Point2f& a, const Point2f& b, float t) {
        return Point2f{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
    };
    const Point2f top = lerp(topLeft, topRight, u);
    const Point2f bottom = lerp(bottomLeft, bottomRight, u);
    return lerp(top, bottom, v);
}

Point2f cubicPoints(const Point2f& p0, const Point2f& p1, const Point2f& p2,
                    const Point2f& p3, float t) {
    const float s = 1.0f - t;
    const float a = s * s * s;
    const float b = 3.0f * s * s * t;
    const float c = 3.0f * s * t * t;
    const float e = t * t * t;
    return Point2f{a * p0.x + b * p1.x + c * p2.x + e * p3.x,
                   a * p0.y + b * p1.y + c * p2.y + e * p3.y};
}

Point2f catmullRomPoints(const Point2f& p0, const Point2f& p1, const Point2f& p2,
                         const Point2f& p3, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    auto f = [&](float a, float b, float c, float d) {
        return 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 +
                       (3.0f * b - a - 3.0f * c + d) * t3);
    };
    return Point2f{f(p0.x, p1.x, p2.x, p3.x), f(p0.y, p1.y, p2.y, p3.y)};
}

/// Warp mesh UV offset sampling. Linear bilinear and Bezier bicubic/Catmull-Rom modes
/// adapted from openVJ's warp grid_point (GPL-3.0-or-later, crates/openvj-core/src/output.rs).
Point2f warpOffset(const WarpMesh& mesh, float u, float v) {
    if (mesh.cols < 2 || mesh.rows < 2) return {};
    const int cols = mesh.cols;
    const int rows = mesh.rows;
    if (mesh.offsets.size() != static_cast<size_t>(cols) * static_cast<size_t>(rows)) return {};
    const auto get = [&](int c, int r) { return mesh.offsets[static_cast<size_t>(r) * cols + c]; };
    const auto at = [&](int c, int r) {
        struct Edge {
            int near = 0;
            int farIndex = 0;
            float k = 0.0f;
        };
        auto edge = [](int i, int n) {
            if (i < 0) return Edge{0, 1, static_cast<float>(i)};
            if (i >= n) return Edge{n - 1, n - 2, static_cast<float>(i - (n - 1))};
            return Edge{i, i, 0.0f};
        };
        const Edge ec = edge(c, cols);
        const Edge er = edge(r, rows);
        const Point2f p = get(ec.near, er.near);
        const Point2f dc{p.x - get(ec.farIndex, er.near).x, p.y - get(ec.farIndex, er.near).y};
        const Point2f dr{p.x - get(ec.near, er.farIndex).x, p.y - get(ec.near, er.farIndex).y};
        return Point2f{p.x + dc.x * std::abs(ec.k) + dr.x * std::abs(er.k),
                       p.y + dc.y * std::abs(ec.k) + dr.y * std::abs(er.k)};
    };
    const float cu = clamp01(u);
    const float cv = clamp01(v);
    const float fx = cu * static_cast<float>(cols - 1);
    const float fy = cv * static_cast<float>(rows - 1);
    const int cx = std::min(static_cast<int>(std::floor(fx)), cols - 2);
    const int cy = std::min(static_cast<int>(std::floor(fy)), rows - 2);
    const float tx = fx - static_cast<float>(cx);
    const float ty = fy - static_cast<float>(cy);
    if (!mesh.bezier) {
        return bilinearPoints(at(cx, cy), at(cx + 1, cy), at(cx + 1, cy + 1), at(cx, cy + 1),
                              tx, ty);
    }
    if ((cols - 1) % 3 == 0 && (rows - 1) % 3 == 0) {
        // One bicubic Bezier patch per 3x3 block of grid cells.
        const int blocksX = (cols - 1) / 3;
        const int blocksY = (rows - 1) / 3;
        const float bx = cu * static_cast<float>(blocksX);
        const float by = cv * static_cast<float>(blocksY);
        const int px = std::min(static_cast<int>(std::floor(bx)), blocksX - 1);
        const int py = std::min(static_cast<int>(std::floor(by)), blocksY - 1);
        const float tbx = bx - static_cast<float>(px);
        const float tby = by - static_cast<float>(py);
        auto rowPoint = [&](int r) {
            const int c = px * 3;
            return cubicPoints(get(c, r), get(c + 1, r), get(c + 2, r), get(c + 3, r), tbx);
        };
        const int r = py * 3;
        return cubicPoints(rowPoint(r), rowPoint(r + 1), rowPoint(r + 2), rowPoint(r + 3), tby);
    }
    auto rowPoint = [&](int r) {
        return catmullRomPoints(at(cx - 1, r), at(cx, r), at(cx + 1, r), at(cx + 2, r), tx);
    };
    return catmullRomPoints(rowPoint(cy - 1), rowPoint(cy), rowPoint(cy + 1), rowPoint(cy + 2),
                            ty);
}

std::array<double, 9> quadHomography(const std::array<Point2f, 4>& quad) {
    std::array<double, 9> h{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double sx[4] = {0.0, 1.0, 1.0, 0.0};
    const double sy[4] = {0.0, 0.0, 1.0, 1.0};
    double a[8][9]{};
    for (int i = 0; i < 4; ++i) {
        const double x = sx[i], y = sy[i];
        const double X = quad[static_cast<size_t>(i)].x;
        const double Y = quad[static_cast<size_t>(i)].y;
        a[2 * i][0] = x;
        a[2 * i][1] = y;
        a[2 * i][2] = 1.0;
        a[2 * i][6] = -X * x;
        a[2 * i][7] = -X * y;
        a[2 * i][8] = X;
        a[2 * i + 1][3] = x;
        a[2 * i + 1][4] = y;
        a[2 * i + 1][5] = 1.0;
        a[2 * i + 1][6] = -Y * x;
        a[2 * i + 1][7] = -Y * y;
        a[2 * i + 1][8] = Y;
    }
    for (int col = 0; col < 8; ++col) {
        int pivot = col;
        for (int r = col + 1; r < 8; ++r)
            if (std::abs(a[r][col]) > std::abs(a[pivot][col])) pivot = r;
        if (std::abs(a[pivot][col]) < 1e-9) return h;
        if (pivot != col)
            for (int c = col; c < 9; ++c) std::swap(a[pivot][c], a[col][c]);
        const double div = a[col][col];
        for (int c = col; c < 9; ++c) a[col][c] /= div;
        for (int r = 0; r < 8; ++r) {
            if (r == col) continue;
            const double factor = a[r][col];
            if (factor == 0.0) continue;
            for (int c = col; c < 9; ++c) a[r][c] -= factor * a[col][c];
        }
    }
    h = {a[0][8], a[1][8], a[2][8], a[3][8], a[4][8], a[5][8], a[6][8], a[7][8], 1.0};
    return h;
}

std::array<double, 9> invertHomography(const std::array<double, 9>& m) {
    const double a = m[0], b = m[1], c = m[2];
    const double d = m[3], e = m[4], f = m[5];
    const double g = m[6], h = m[7], i = m[8];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::abs(det) < 1e-12) return {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double inv = 1.0 / det;
    return {(e * i - f * h) * inv, (c * h - b * i) * inv, (b * f - c * e) * inv,
            (f * g - d * i) * inv, (a * i - c * g) * inv, (c * d - a * f) * inv,
            (d * h - e * g) * inv, (b * g - a * h) * inv, (a * e - b * d) * inv};
}

Point2f applyHomography(const std::array<double, 9>& h, float u, float v) {
    const double x = h[0] * u + h[1] * v + h[2];
    const double y = h[3] * u + h[4] * v + h[5];
    const double w = h[6] * u + h[7] * v + h[8];
    if (std::abs(w) < 1e-12) return Point2f{1e9f, 1e9f};
    return Point2f{static_cast<float>(x / w), static_cast<float>(y / w)};
}

bool pointInPolygon(const std::vector<Point2f>& poly, float x, float y) {
    if (poly.size() < 3) return false;
    bool inside = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Point2f& a = poly[i];
        const Point2f& b = poly[j];
        const bool intersect =
            ((a.y > y) != (b.y > y)) &&
            (x < (b.x - a.x) * (y - a.y) / (b.y - a.y + 1e-12f) + a.x);
        if (intersect) inside = !inside;
    }
    return inside;
}

std::vector<Point2f> smoothClosedBezier(const std::vector<Point2f>& pts) {
    if (pts.size() < 3) return pts;
    const int steps = 8;
    std::vector<Point2f> out;
    const size_t n = pts.size();
    for (size_t i = 0; i < n; ++i) {
        const Point2f p0 = pts[(i + n - 1) % n];
        const Point2f p1 = pts[i];
        const Point2f p2 = pts[(i + 1) % n];
        const Point2f p3 = pts[(i + 2) % n];
        for (int s = 0; s < steps; ++s) {
            const float t = static_cast<float>(s) / steps;
            const float t2 = t * t, t3 = t2 * t;
            const float cx = 0.5f * ((2.0f * p1.x) + (-p0.x + p2.x) * t +
                                     (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                                     (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3);
            const float cy = 0.5f * ((2.0f * p1.y) + (-p0.y + p2.y) * t +
                                     (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                                     (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3);
            out.push_back({cx, cy});
        }
    }
    return out;
}

bool maskVisible(const MaskDef& mask, float u, float v) {
    if (!mask.enabled) return true;
    if (mask.points.size() < 3) return true;
    const auto& poly = mask.bezier ? smoothClosedBezier(mask.points) : mask.points;
    const bool inside = pointInPolygon(poly, u, v);
    return mask.invert ? !inside : inside;
}

bool outputMasksVisible(const std::vector<MaskDef>& masks, float u, float v) {
    for (const MaskDef& mask : masks) {
        if (!mask.enabled) continue;
        if (!maskVisible(mask, u, v)) return false;
    }
    return true;
}

void drawLine(Image& img, float x0, float y0, float x1, float y1, const ColorF& color) {
    const int steps =
        std::max(1, static_cast<int>(std::max(std::abs(x1 - x0), std::abs(y1 - y0))));
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int x = static_cast<int>(std::lround(x0 + (x1 - x0) * t));
        const int y = static_cast<int>(std::lround(y0 + (y1 - y0) * t));
        if (x >= 0 && y >= 0 && x < img.width && y < img.height)
            writePixel(img, x, y, color);
    }
}

/// Inverse of the Output placement transform: screen UV -> warp-space UV.
Point2f inverseOutputTransform(const OutputTransform& out, float u, float v) {
    const float dx = (u - 0.5f - out.x) / out.scaleX;
    const float dy = (v - 0.5f - out.y) / out.scaleY;
    const float rad = -out.rotationDeg * 3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float rx = dx * c - dy * s;
    const float ry = dx * s + dy * c;
    return Point2f{rx + 0.5f, ry + 0.5f};
}

/// Forward version used for calibration overlays.
Point2f forwardOutputTransform(const OutputTransform& out, float u, float v) {
    const float dx = (u - 0.5f) * out.scaleX;
    const float dy = (v - 0.5f) * out.scaleY;
    const float rad = out.rotationDeg * 3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float rx = dx * c - dy * s;
    const float ry = dx * s + dy * c;
    return Point2f{rx + 0.5f + out.x, ry + 0.5f + out.y};
}

Point2f localToStageUv(const InputSelection& input, float u, float v) {
    if (input.mode == RegionMode::Polygon && input.polygon.size() >= 3) {
        if (input.polygon.size() == 4) {
            std::array<Point2f, 4> quad{input.polygon[0], input.polygon[1], input.polygon[2],
                                        input.polygon[3]};
            return applyHomography(quadHomography(quad), u, v);
        }
        float minX = input.polygon[0].x, maxX = input.polygon[0].x;
        float minY = input.polygon[0].y, maxY = input.polygon[0].y;
        for (const Point2f& p : input.polygon) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        const float sx = minX + u * (maxX - minX);
        const float sy = minY + v * (maxY - minY);
        if (!pointInPolygon(input.polygon, sx, sy)) return Point2f{-1.0f, -1.0f};
        return Point2f{sx, sy};
    }
    const RectF& r = input.region;
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const float ox = (u - 0.5f) * r.w;
    const float oy = (v - 0.5f) * r.h;
    if (input.rotationDeg != 0.0f) {
        const float rad = input.rotationDeg * 3.14159265358979323846f / 180.0f;
        const float c = std::cos(rad), s = std::sin(rad);
        return Point2f{cx + ox * c - oy * s, cy + ox * s + oy * c};
    }
    return Point2f{cx + ox, cy + oy};
}

void applyColorCorrection(ColorF& c, const ColorCorrection& cc) {
    auto channel = [&](float v, float mul) {
        float x = (v - 0.5f) * cc.contrast + 0.5f;
        x *= cc.brightness * mul;
        return clamp01(x);
    };
    c.r = channel(c.r, cc.r);
    c.g = channel(c.g, cc.g);
    c.b = channel(c.b, cc.b);
}

void drawCalibrationOverlay(Image& img, const StageProject& project,
                            const ScreenDef& screen) {
    if (!img.valid()) return;
    const float w = static_cast<float>(img.width);
    const float h = static_cast<float>(img.height);
    const ColorF grid{0.22f, 0.72f, 0.62f, 1.0f};
    const ColorF outline{1.0f, 0.82f, 0.18f, 1.0f};
    const ColorF meshColor{0.35f, 0.62f, 1.0f, 1.0f};
    for (int g = 1; g < 4; ++g) {
        const float t = static_cast<float>(g) / 4.0f;
        drawLine(img, t * w, 0, t * w, h, grid);
        drawLine(img, 0, t * h, w, t * h, grid);
    }
    for (const SliceDef& slice : project.slices) {
        if (slice.screenId != screen.id || !slice.enabled) continue;
        const auto H = quadHomography(slice.output.perspective);
        auto screenPoint = [&](float u, float v) {
            const Point2f q = applyHomography(H, u, v);
            const Point2f p = forwardOutputTransform(slice.output, q.x, q.y);
            return Point2f{p.x * w, p.y * h};
        };
        for (int i = 0; i < 4; ++i) {
            const float u0 = (i == 0 || i == 3) ? 0.0f : 1.0f;
            const float v0 = (i < 2) ? 0.0f : 1.0f;
            const float u1 = (i == 0 || i == 1) ? 1.0f : 0.0f;
            const float v1 = (i == 0 || i == 3) ? 0.0f : 1.0f;
            const Point2f a = screenPoint(u0, v0);
            const Point2f b = screenPoint(u1, v1);
            drawLine(img, a.x, a.y, b.x, b.y, outline);
        }
        for (int g = 1; g < 4; ++g) {
            const float t = static_cast<float>(g) / 4.0f;
            const Point2f a = screenPoint(t, 0.0f);
            const Point2f b = screenPoint(t, 1.0f);
            const Point2f c = screenPoint(0.0f, t);
            const Point2f d = screenPoint(1.0f, t);
            drawLine(img, a.x, a.y, b.x, b.y, grid);
            drawLine(img, c.x, c.y, d.x, d.y, grid);
        }
        if (slice.output.mesh.cols >= 2 && slice.output.mesh.rows >= 2) {
            for (int r = 0; r < slice.output.mesh.rows; ++r) {
                for (int c = 0; c < slice.output.mesh.cols; ++c) {
                    const float u = static_cast<float>(c) /
                                    static_cast<float>(slice.output.mesh.cols - 1);
                    const float v = static_cast<float>(r) /
                                    static_cast<float>(slice.output.mesh.rows - 1);
                    const Point2f off = warpOffset(slice.output.mesh, u, v);
                    const Point2f p = screenPoint(clamp01(u + off.x), clamp01(v + off.y));
                    if (c + 1 < slice.output.mesh.cols) {
                        const float u2 = static_cast<float>(c + 1) /
                                         static_cast<float>(slice.output.mesh.cols - 1);
                        const Point2f off2 = warpOffset(slice.output.mesh, u2, v);
                        const Point2f p2 = screenPoint(clamp01(u2 + off2.x), clamp01(v + off2.y));
                        drawLine(img, p.x, p.y, p2.x, p2.y, meshColor);
                    }
                    if (r + 1 < slice.output.mesh.rows) {
                        const float v2 = static_cast<float>(r + 1) /
                                         static_cast<float>(slice.output.mesh.rows - 1);
                        const Point2f off2 = warpOffset(slice.output.mesh, u, v2);
                        const Point2f p2 = screenPoint(clamp01(u + off2.x), clamp01(v2 + off2.y));
                        drawLine(img, p.x, p.y, p2.x, p2.y, meshColor);
                    }
                }
            }
        }
    }
}

} // namespace

Image makeTestCard(int width, int height) {
    Image img;
    img.allocate(std::max(16, width), std::max(16, height));
    const float w = static_cast<float>(img.width);
    const float h = static_cast<float>(img.height);
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            uint8_t* px = &img.rgba[(static_cast<size_t>(y) * img.width + x) * 4];
            const float u = (x + 0.5f) / w;
            const float v = (y + 0.5f) / h;
            // Colour bars + grayscale ramp + grid + diagonals.
            const int bar = std::min(7, static_cast<int>(u * 8.0f));
            static const uint8_t bars[8][3] = {{235, 235, 235}, {235, 235, 40},  {40, 235, 235},
                                               {40, 235, 40},   {235, 40, 235},  {235, 40, 40},
                                               {40, 40, 235},   {25, 25, 25}};
            uint8_t r = bars[bar][0], g = bars[bar][1], b = bars[bar][2];
            const float gray = u * 255.0f;
            const float blend = v > 0.75f ? (v - 0.75f) * 4.0f : 0.0f;
            r = static_cast<uint8_t>(r * (1.0f - blend) + gray * blend);
            g = static_cast<uint8_t>(g * (1.0f - blend) + gray * blend);
            b = static_cast<uint8_t>(b * (1.0f - blend) + gray * blend);
            const bool grid = std::abs(u * 8.0f - std::round(u * 8.0f)) < 0.004f ||
                              std::abs(v * 8.0f - std::round(v * 8.0f)) < 0.004f;
            const bool diag = std::abs(u - v) < 0.003f || std::abs(u + v - 1.0f) < 0.003f;
            if (grid || diag) {
                r = 255;
                g = 255;
                b = 255;
            }
            px[0] = r;
            px[1] = g;
            px[2] = b;
            px[3] = 255;
        }
    }
    return img;
}

Image makeAlignmentChart(int width, int height) {
    Image img;
    const int w = std::max(16, width);
    const int h = std::max(16, height);
    img.allocate(w, h, 18, 18, 20, 255);
    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(h);
    const float minDim = std::min(fw, fh);
    const float lineW = std::max(1.0f, std::round(minDim / 720.0f));
    const ColorF border{0.92f, 0.92f, 0.92f, 1.0f};
    const ColorF major{0.82f, 0.82f, 0.82f, 1.0f};
    const ColorF minor{0.34f, 0.34f, 0.36f, 1.0f};
    const ColorF fine{0.22f, 0.22f, 0.24f, 1.0f};
    const ColorF diagonal{0.42f, 0.42f, 0.45f, 1.0f};
    const ColorF circle{0.72f, 0.72f, 0.74f, 1.0f};
    auto stroke = [&](float x0, float y0, float x1, float y1, const ColorF& c, float th) {
        const int layers = std::max(1, static_cast<int>(std::round(th)));
        const float half = (layers - 1) * 0.5f;
        for (int oy = 0; oy < layers; ++oy)
            for (int ox = 0; ox < layers; ++ox)
                drawLine(img, x0 + (ox - half), y0 + (oy - half), x1 + (ox - half),
                         y1 + (oy - half), c);
    };
    // High-frequency square grid: cells based on 1/16 of the width (openVJ/WATCHOUT style),
    // minor lines every cell, major lines every 4 cells, plus a brighter center cross.
    const float cell = fw / 16.0f;
    for (int i = 0; i <= 16; ++i) {
        const float x = i * cell;
        const bool isCenter = i == 8;
        const bool isMajor = (i % 4) == 0;
        stroke(x, 0.0f, x, fh, isCenter ? border : (isMajor ? major : minor),
               isCenter ? lineW * 2.0f : (isMajor ? lineW * 1.5f : lineW));
    }
    const int rows = static_cast<int>(std::ceil(fh / cell));
    for (int j = 0; j <= rows; ++j) {
        const float y = j * cell;
        const bool isCenter = std::abs(y - fh * 0.5f) <= cell * 0.25f;
        const bool isMajor = (j % 4) == 0;
        stroke(0.0f, y, fw, y, isCenter ? border : (isMajor ? major : minor),
               isCenter ? lineW * 2.0f : (isMajor ? lineW * 1.5f : lineW));
    }
    // Sub-grid ticks for focus/MTF checking (every 1/4 cell, faint); only when they are
    // at least 3 px apart so small canvases stay readable.
    const float sub = cell * 0.25f;
    if (sub >= 3.0f) {
        for (float x = 0.0f; x <= fw + 0.5f; x += sub) {
            stroke(x, 0.0f, x, fh, fine, 1.0f);
        }
        for (float y = 0.0f; y <= fh + 0.5f; y += sub) {
            stroke(0.0f, y, fw, y, fine, 1.0f);
        }
    }
    // Diagonals and centered circles expose keystone/warp distortion.
    stroke(0.0f, 0.0f, fw, fh, diagonal, lineW);
    stroke(fw, 0.0f, 0.0f, fh, diagonal, lineW);
    const float cx = fw * 0.5f;
    const float cy = fh * 0.5f;
    for (float radiusFactor : {0.25f, 0.40f, 0.48f}) {
        const float radius = minDim * radiusFactor;
        const int steps = std::max(48, static_cast<int>(radius * 1.5f));
        float px = cx + radius;
        float py = cy;
        for (int i = 1; i <= steps; ++i) {
            const float a = static_cast<float>(i) / steps * 6.28318530718f;
            const float nx = cx + radius * std::cos(a);
            const float ny = cy + radius * std::sin(a);
            stroke(px, py, nx, ny, circle, lineW);
            px = nx;
            py = ny;
        }
    }
    // Frame border and corner registration boxes.
    stroke(0.0f, 0.0f, fw - 1.0f, 0.0f, border, lineW * 2.0f);
    stroke(0.0f, fh - 1.0f, fw - 1.0f, fh - 1.0f, border, lineW * 2.0f);
    stroke(0.0f, 0.0f, 0.0f, fh - 1.0f, border, lineW * 2.0f);
    stroke(fw - 1.0f, 0.0f, fw - 1.0f, fh - 1.0f, border, lineW * 2.0f);
    const float box = std::max(10.0f, minDim * 0.06f);
    for (int corner = 0; corner < 4; ++corner) {
        const float x0 = (corner == 0 || corner == 3) ? cell : fw - cell - box;
        const float y0 = (corner < 2) ? cell : fh - cell - box;
        stroke(x0, y0, x0 + box, y0, major, lineW);
        stroke(x0, y0 + box, x0 + box, y0 + box, major, lineW);
        stroke(x0, y0, x0, y0 + box, major, lineW);
        stroke(x0 + box, y0, x0 + box, y0 + box, major, lineW);
    }
    // Center cross on top of diagonals/circles so it always reads as the brightest line.
    stroke(cx, 0.0f, cx, fh, border, lineW * 2.0f);
    stroke(0.0f, cy, fw, cy, border, lineW * 2.0f);
    return img;
}

std::array<float, 9> computeHomographyForQuad(const std::array<Point2f, 4>& quad) {
    const std::array<double, 9> h = quadHomography(quad);
    std::array<float, 9> out{};
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(h[i]);
    return out;
}

std::array<float, 9> invertHomography3x3(const std::array<float, 9>& m) {
    std::array<double, 9> d{};
    for (size_t i = 0; i < d.size(); ++i) d[i] = static_cast<double>(m[i]);
    const std::array<double, 9> inv = invertHomography(d);
    std::array<float, 9> out{};
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(inv[i]);
    return out;
}

Point2f applyHomography3x3(const std::array<float, 9>& h, float u, float v) {
    const double x = h[0] * u + h[1] * v + h[2];
    const double y = h[3] * u + h[4] * v + h[5];
    const double w = h[6] * u + h[7] * v + h[8];
    if (std::abs(w) < 1e-12) return Point2f{1e9f, 1e9f};
    return Point2f{static_cast<float>(x / w), static_cast<float>(y / w)};
}

Point2f evaluateWarpOffset(const WarpMesh& mesh, float u, float v) {
    return warpOffset(mesh, u, v);
}

bool subdivideWarpMesh(WarpMesh& mesh, int maxNodes) {
    int oldCols = mesh.cols;
    int oldRows = mesh.rows;
    bool sourceBezier = mesh.bezier;
    const bool valid =
        oldCols >= 2 && oldRows >= 2 &&
        mesh.offsets.size() == static_cast<size_t>(oldCols) * static_cast<size_t>(oldRows);
    if (!valid) {
        // No usable grid yet: treat the output quad as an identity 2x2 control grid.
        oldCols = 2;
        oldRows = 2;
        mesh.cols = 2;
        mesh.rows = 2;
        mesh.offsets.assign(4, Point2f{0.0f, 0.0f});
        // An empty/malformed grid has no Bezier cage to preserve; start editable and linear.
        sourceBezier = false;
        mesh.bezier = false;
    }

    const int cap = std::max(2, maxNodes);
    const int newCols = std::min(cap, 2 * oldCols - 1);
    const int newRows = std::min(cap, 2 * oldRows - 1);
    // A linear grid already at the density cap has nothing to add. A Bezier grid is baked to a
    // linear mesh below, so the mode conversion itself is still a meaningful operation.
    if (newCols == oldCols && newRows == oldRows && !sourceBezier) return false;

    WarpMesh denser;
    denser.cols = newCols;
    denser.rows = newRows;
    // Subdivision bakes to an editable linear grid (see warpOffset resampling above).
    denser.bezier = false;
    denser.offsets.resize(static_cast<size_t>(newCols) * static_cast<size_t>(newRows),
                          Point2f{0.0f, 0.0f});
    for (int r = 0; r < newRows; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(newRows - 1);
        for (int c = 0; c < newCols; ++c) {
            const float u = static_cast<float>(c) / static_cast<float>(newCols - 1);
            denser.offsets[static_cast<size_t>(r) * newCols + c] = warpOffset(mesh, u, v);
        }
    }
    mesh = std::move(denser);
    return true;
}

std::vector<Point2f> flattenMaskPolygon(const MaskDef& mask) {
    if (mask.bezier) return smoothClosedBezier(mask.points);
    return mask.points;
}

bool maskVisibleAt(const MaskDef& mask, float u, float v) {
    return maskVisible(mask, u, v);
}

bool pointInsidePolygon(const std::vector<Point2f>& poly, float x, float y) {
    return pointInPolygon(poly, x, y);
}

void applyScreenAdjustments(Image& image, const ScreenAdjustments& adjustments) {
    if (!image.valid()) return;
    auto channel = [&](float v, float mul) {
        float x = (v * adjustments.brightness - 0.5f) * adjustments.contrast + 0.5f;
        x *= mul * adjustments.opacity;
        return clamp01(x);
    };
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        image.rgba[i] = static_cast<uint8_t>(
            std::lround(channel(image.rgba[i] / 255.0f, adjustments.r) * 255.0f));
        image.rgba[i + 1] = static_cast<uint8_t>(
            std::lround(channel(image.rgba[i + 1] / 255.0f, adjustments.g) * 255.0f));
        image.rgba[i + 2] = static_cast<uint8_t>(
            std::lround(channel(image.rgba[i + 2] / 255.0f, adjustments.b) * 255.0f));
        image.rgba[i + 3] = 255;
    }
}

Image StageCompositor::renderStage(const StageProject& project,
                                   const SourceRuntime& sources, const Image* base) const {
    stats_ = CompositeStats{};
    const StageDef* stage = activeStage(project);
    if (!stage) return Image{};
    Image canvas;
    canvas.allocate(stage->canvasWidth, stage->canvasHeight, stage->background.r,
                    stage->background.g, stage->background.b, stage->background.a);
    if (base && base->valid()) {
        // Default Rona input / Test Card: stretch to fill the Stage canvas regardless of
        // the source's native aspect ratio (Stage canvas wins).
        const float cw = static_cast<float>(canvas.width);
        const float ch = static_cast<float>(canvas.height);
        for (int y = 0; y < canvas.height; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / ch;
            for (int x = 0; x < canvas.width; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / cw;
                writePixel(canvas, x, y, sampleBilinear(*base, u, v));
            }
        }
    }

    std::set<uint64_t> usedSources;
    std::vector<const LayerDef*> ordered;
    ordered.reserve(stage->layers.size());
    for (const LayerDef& layer : stage->layers) ordered.push_back(&layer);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const LayerDef* a, const LayerDef* b) { return a->zOrder < b->zOrder; });

    for (const LayerDef* layer : ordered) {
        if (!layer->visible || layer->opacity <= 0.0f) continue;
        const Image* frame = sources.effectiveFrame(layer->sourceId);
        if (!frame || !frame->valid()) continue;
        usedSources.insert(layer->sourceId);
        ++stats_.layersDrawn;
        ++stats_.instances;
        compositeStageLayer(canvas, *layer, *frame);
    }
    stats_.uniqueSources = static_cast<int>(usedSources.size());
    stats_.frameCopies = 0;
    return canvas;
}

Image StageCompositor::renderStageLayer(const StageProject& project,
                                        const SourceRuntime& sources,
                                        uint64_t stageLayerId) const {
    const StageDef* stage = activeStage(project);
    if (!stage || stageLayerId == 0) return {};
    Image canvas;
    // Isolated layer raster: neutral black outside the layer's own transformed area so
    // stage background/composition does not leak into direct-layer Input Selection.
    canvas.allocate(stage->canvasWidth, stage->canvasHeight, 0, 0, 0, 255);
    const LayerDef* found = nullptr;
    auto search = [&](const StageDef& candidate) {
        if (found) return;
        for (const LayerDef& layer : candidate.layers) {
            if (layer.id == stageLayerId) {
                found = &layer;
                return;
            }
        }
    };
    search(*stage);
    if (!found) {
        for (const StageDef& candidate : project.stages) {
            search(candidate);
            if (found) break;
        }
    }
    if (!found) return canvas;
    const Image* frame = sources.effectiveFrame(found->sourceId);
    if (frame && frame->valid()) compositeStageLayer(canvas, *found, *frame);
    return canvas;
}

Image StageCompositor::renderScreen(const StageProject& project, const Image& stageRaster,
                                    const ScreenDef& screen, bool calibration,
                                    const std::map<uint64_t, Image>* layerRasters,
                                    TestPatternMode mode) const {
    Image output;
    const int ow = std::clamp(screen.width, d::kMinCanvasSize, d::kMaxScreenDim);
    const int oh = std::clamp(screen.height, d::kMinCanvasSize, d::kMaxScreenDim);
    // WATCHOUT-style output diagnosis: Muted / White bypass the entire mapping pipeline.
    if (mode == TestPatternMode::Muted) {
        output.allocate(ow, oh, 0, 0, 0, 255);
        return output;
    }
    if (mode == TestPatternMode::White) {
        output.allocate(ow, oh, 255, 255, 255, 255);
        // White point / colour correction still applies so it can be calibrated visually,
        // but warp and masks are bypassed.
        applyScreenAdjustments(output, screen.adjustments);
        return output;
    }
    const bool maskedMode = mode == TestPatternMode::Masked;
    const bool patternMode = mode == TestPatternMode::Pattern;
    output.allocate(ow, oh, 0, 0, 0, 255);
    if (!stageRaster.valid() && !maskedMode && !patternMode) return output;
    Image patternRaster;
    const Image* patternOverride = nullptr;
    if (patternMode) {
        // Pattern diagnostics do not depend on live Stage content; use the Stage raster
        // size when available, otherwise fall back to the active Stage/screen size.
        int pw = stageRaster.valid() ? stageRaster.width : 0;
        int ph = stageRaster.valid() ? stageRaster.height : 0;
        if (pw <= 0 || ph <= 0) {
            if (const StageDef* stage = activeStage(project)) {
                pw = stage->canvasWidth;
                ph = stage->canvasHeight;
            } else {
                pw = ow;
                ph = oh;
            }
        }
        patternRaster = makeAlignmentChart(pw, ph);
        patternOverride = &patternRaster;
    }

    // Solo rules are per Screen (like a slice screen stack on stage).
    bool anySolo = false;
    for (const SliceDef& slice : project.slices) {
        if (slice.screenId == screen.id && slice.enabled && !slice.input.bypass &&
            slice.input.solo) {
            anySolo = true;
            break;
        }
    }

    const SoftEdgeMap autoEdges = computeSoftEdgeWidths(project);
    std::vector<const SliceDef*> slices;
    for (const SliceDef& slice : project.slices) {
        if (slice.screenId != screen.id || !slice.enabled) continue;
        if (slice.input.bypass) continue;
        if (anySolo && !slice.input.solo) continue;
        slices.push_back(&slice);
    }
    std::stable_sort(slices.begin(), slices.end(),
                     [](const SliceDef* a, const SliceDef* b) { return a->zOrder < b->zOrder; });

    const float w = static_cast<float>(ow);
    const float h = static_cast<float>(oh);
    for (const SliceDef* slicePtr : slices) {
        const SliceDef& slice = *slicePtr;
        SoftEdgeWidths blendWidths{slice.output.blend.left, slice.output.blend.right,
                                   slice.output.blend.top, slice.output.blend.bottom};
        if (slice.output.blend.autoOverlap) {
            const auto it = autoEdges.find(slice.id);
            if (it != autoEdges.end())
                blendWidths = it->second;
            else
                blendWidths = SoftEdgeWidths{};
        }
        const auto perspectiveH = quadHomography(slice.output.perspective);
        const auto inversePerspective = invertHomography(perspectiveH);
        // Input routing: default slice takes the composed Stage raster; useStageLayer
        // takes directly from one isolated Stage layer when the host supplies its raster.
        // Pattern replaces show content with the alignment chart; Masked uses a white field.
        const Image* sourceRaster = patternOverride ? patternOverride : &stageRaster;
        if (!patternOverride && !maskedMode && slice.input.useStageLayer &&
            slice.input.stageLayerId != 0 && layerRasters) {
            const auto layerIt = layerRasters->find(slice.input.stageLayerId);
            if (layerIt != layerRasters->end() && layerIt->second.valid())
                sourceRaster = &layerIt->second;
        }
        for (int y = 0; y < oh; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / h;
            for (int x = 0; x < ow; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / w;
                // Tab 3 output masks in Screen UV space.
                if (!outputMasksVisible(slice.output.masks, u, v)) continue;
                // Screen UV -> output placement transform -> perspective warped UV.
                const Point2f warped = inverseOutputTransform(slice.output, u, v);
                const Point2f local = applyHomography(inversePerspective, warped.x, warped.y);
                if (local.x < 0.0f || local.x > 1.0f || local.y < 0.0f || local.y > 1.0f)
                    continue;
                const float localU = local.x;
                const float localV = local.y;
                // Tab 2 input mask in slice-local UV.
                if (!maskVisible(slice.input.mask, localU, localV)) continue;
                // Warp offsets are the forward displacement of the content: the editor
                // draws grid node (u,v) at (u+off), so the pixel shown at `local` must
                // sample the source at (local-off). Otherwise the image slides opposite
                // to the grid handles the user drags.
                const Point2f meshOff = warpOffset(slice.output.mesh, localU, localV);
                float su = localU - meshOff.x;
                float sv = localV - meshOff.y;
                if (slice.output.flipH) su = 1.0f - su;
                if (slice.output.flipV) sv = 1.0f - sv;
                if (su < 0.0f || su > 1.0f || sv < 0.0f || sv > 1.0f) continue;
                ColorF src;
                if (maskedMode) {
                    // Masked: white field passes through warp/mask/soft-edge geometry only.
                    src = ColorF{1.0f, 1.0f, 1.0f, 1.0f};
                } else {
                    const Point2f stageUv = localToStageUv(slice.input, su, sv);
                    if (stageUv.x < 0.0f || stageUv.x > 1.0f || stageUv.y < 0.0f ||
                        stageUv.y > 1.0f)
                        continue;
                    src = sampleBilinear(*sourceRaster, stageUv.x, stageUv.y);
                    if (src.a <= 0.0f) continue;
                    applyColorCorrection(src, slice.output.color);
                    if (slice.output.isKey) {
                        const float luma = 0.299f * src.r + 0.587f * src.g + 0.114f * src.b;
                        src.r = src.g = src.b = luma;
                        src.a = 1.0f;
                    }
                }
                const float edge = edgeBlendFactor(slice.output.blend, blendWidths, localU, localV);
                src.r *= edge;
                src.g *= edge;
                src.b *= edge;
                blendPixel(output, x, y, src, BlendMode::Normal, slice.output.blackBg);
            }
        }
    }

    applyScreenAdjustments(output, screen.adjustments);
    if (calibration) drawCalibrationOverlay(output, project, screen);
    return output;
}

} // namespace rona::stage
