#include "rona/domain/transform.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

} // namespace

FitRegion fitRegion(float canvasW, float canvasH, float viewW, float viewH, FitMode mode) {
    FitRegion region;
    if (canvasW <= 0.0f || canvasH <= 0.0f || viewW <= 0.0f || viewH <= 0.0f) return region;

    switch (mode) {
    case FitMode::Stretch:
        region.w = viewW;
        region.h = viewH;
        break;
    case FitMode::OneToOne:
        region.w = canvasW;
        region.h = canvasH;
        break;
    case FitMode::Fill: {
        const float scale = std::max(viewW / canvasW, viewH / canvasH);
        region.w = canvasW * scale;
        region.h = canvasH * scale;
        break;
    }
    case FitMode::Fit:
    default: {
        const float scale = std::min(viewW / canvasW, viewH / canvasH);
        region.w = canvasW * scale;
        region.h = canvasH * scale;
        break;
    }
    }
    region.x = (viewW - region.w) * 0.5f;
    region.y = (viewH - region.h) * 0.5f;
    return region;
}

const char* fitModeName(FitMode mode) {
    switch (mode) {
    case FitMode::Fill: return "Fill";
    case FitMode::Stretch: return "Stretch";
    case FitMode::OneToOne: return "1:1";
    case FitMode::Fit:
    default: return "Fit";
    }
}

void clipBaseSize(const ClipGeometry& geometry, float compW, float compH, float sourceW,
                  float sourceH, float& width, float& height) {
    width = 0.0f;
    height = 0.0f;
    if (sourceW <= 0.0f || sourceH <= 0.0f || compW <= 0.0f || compH <= 0.0f) return;

    // An explicit box wins over the resize mode, like the inspector implies.
    if (geometry.width > 0 || geometry.height > 0) {
        width = static_cast<float>(std::max(geometry.width, 0));
        height = static_cast<float>(std::max(geometry.height, 0));
        if (width <= 0.0f)
            width = height * sourceW / sourceH;
        else if (height <= 0.0f)
            height = width * sourceH / sourceW;
        return;
    }

    switch (std::clamp(geometry.resize_mode, 0, 3)) {
    case 0: { // Fill: cover the canvas, edges cropped
        const float scale = std::max(compW / sourceW, compH / sourceH);
        width = sourceW * scale;
        height = sourceH * scale;
        break;
    }
    case 2: // Stretch: exactly the canvas
        width = compW;
        height = compH;
        break;
    case 3: // Original: 100% in composition units
        width = sourceW;
        height = sourceH;
        break;
    default: { // Fit: contained
        const float scale = std::min(compW / sourceW, compH / sourceH);
        width = sourceW * scale;
        height = sourceH * scale;
        break;
    }
    }

    // Box explicitly sized on one axis only keeps the source aspect.
    if (geometry.width > 0 && geometry.height <= 0 && height > 0.0f) {
        height = width * sourceH / sourceW;
    } else if (geometry.height > 0 && geometry.width <= 0 && width > 0.0f) {
        width = height * sourceW / sourceH;
    }
}

void clipBaseSize(const Clip& clip, float compW, float compH, float sourceW, float sourceH,
                  float& width, float& height) {
    ClipGeometry geometry;
    geometry.width = clip.width;
    geometry.height = clip.height;
    geometry.resize_mode = clip.resize_mode;
    clipBaseSize(geometry, compW, compH, sourceW, sourceH, width, height);
}

TransformRect clipItemRect(const ClipGeometry& geometry, float compW, float compH,
                           float sourceW, float sourceH) {
    TransformRect rect;
    rect.cx = compW * 0.5f;
    rect.cy = compH * 0.5f;
    rect.rotation = geometry.rotation_z;

    float width = 0.0f;
    float height = 0.0f;
    clipBaseSize(geometry, compW, compH, sourceW, sourceH, width, height);
    if (width <= 0.0f || height <= 0.0f) return rect;

    rect.w = width * std::clamp(geometry.scale_x, 0.0f, 400.0f) / 100.0f;
    rect.h = height * std::clamp(geometry.scale_y, 0.0f, 400.0f) / 100.0f;

    // Position is a percentage of the composition size, so it is monitor independent.
    rect.cx += std::clamp(geometry.pos_x, -400.0f, 400.0f) * compW / 100.0f;
    rect.cy += std::clamp(geometry.pos_y, -400.0f, 400.0f) * compH / 100.0f;
    return rect;
}

TransformRect clipItemRect(const Clip& clip, float compW, float compH, float sourceW,
                           float sourceH) {
    ClipGeometry geometry;
    geometry.pos_x = clip.pos_x;
    geometry.pos_y = clip.pos_y;
    geometry.scale_x = clip.scale_x;
    geometry.scale_y = clip.scale_y;
    geometry.rotation_z = clip.rotation_z;
    geometry.width = clip.width;
    geometry.height = clip.height;
    geometry.resize_mode = clip.resize_mode;
    return clipItemRect(geometry, compW, compH, sourceW, sourceH);
}

TransformPoint handlePosition(const TransformRect& rect, TransformHandle handle) {
    const float hw = rect.w * 0.5f;
    const float hh = rect.h * 0.5f;
    float lx = 0.0f;
    float ly = 0.0f;
    switch (handle) {
    case TransformHandle::NW: lx = -hw; ly = -hh; break;
    case TransformHandle::N:  lx = 0.0f; ly = -hh; break;
    case TransformHandle::NE: lx = hw; ly = -hh; break;
    case TransformHandle::E:  lx = hw; ly = 0.0f; break;
    case TransformHandle::SE: lx = hw; ly = hh; break;
    case TransformHandle::S:  lx = 0.0f; ly = hh; break;
    case TransformHandle::SW: lx = -hw; ly = hh; break;
    case TransformHandle::W:  lx = -hw; ly = 0.0f; break;
    default: break;
    }

    const float radians = rect.rotation * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(radians);
    const float sn = std::sin(radians);
    return {rect.cx + lx * cs - ly * sn, rect.cy + lx * sn + ly * cs};
}

TransformHandle hitTest(const TransformRect& rect, float x, float y, float tolerance) {
    const float radians = -rect.rotation * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(radians);
    const float sn = std::sin(radians);
    const float dx = x - rect.cx;
    const float dy = y - rect.cy;
    // Point in the rect's local space.
    const float lx = dx * cs - dy * sn;
    const float ly = dx * sn + dy * cs;

    const float hw = std::max(1.0f, rect.w * 0.5f);
    const float hh = std::max(1.0f, rect.h * 0.5f);

    // Handles sit on the outline; test them before the body so corners stay grabbable.
    if (std::fabs(lx) <= hw + tolerance && std::fabs(ly) <= hh + tolerance) {
        const bool nearLeft = std::fabs(lx + hw) <= tolerance;
        const bool nearRight = std::fabs(lx - hw) <= tolerance;
        const bool nearTop = std::fabs(ly + hh) <= tolerance;
        const bool nearBottom = std::fabs(ly - hh) <= tolerance;
        if (nearLeft && nearTop) return TransformHandle::NW;
        if (nearRight && nearTop) return TransformHandle::NE;
        if (nearLeft && nearBottom) return TransformHandle::SW;
        if (nearRight && nearBottom) return TransformHandle::SE;
        if (nearTop && std::fabs(lx) <= hw * 0.5f) return TransformHandle::N;
        if (nearBottom && std::fabs(lx) <= hw * 0.5f) return TransformHandle::S;
        if (nearLeft && std::fabs(ly) <= hh * 0.5f) return TransformHandle::W;
        if (nearRight && std::fabs(ly) <= hh * 0.5f) return TransformHandle::E;
        if (std::fabs(lx) <= hw && std::fabs(ly) <= hh) return TransformHandle::Move;
    }
    return TransformHandle::None;
}

SnapOffset snapOffset(const TransformRect& rect, float compW, float compH, float threshold) {
    SnapOffset offset;
    if (threshold <= 0.0f || compW <= 0.0f || compH <= 0.0f) return offset;

    const float left = rect.cx - rect.w * 0.5f;
    const float right = rect.cx + rect.w * 0.5f;
    const float top = rect.cy - rect.h * 0.5f;
    const float bottom = rect.cy + rect.h * 0.5f;

    // Candidate lines: canvas edges, centre, thirds.
    const float xLines[] = {0.0f, compW / 3.0f, compW * 0.5f, compW * 2.0f / 3.0f, compW};
    const float yLines[] = {0.0f, compH / 3.0f, compH * 0.5f, compH * 2.0f / 3.0f, compH};
    const float xAnchors[] = {left, rect.cx, right};
    const float yAnchors[] = {top, rect.cy, bottom};

    float bestX = threshold + 1.0f;
    float bestY = threshold + 1.0f;
    for (float line : xLines) {
        for (float anchor : xAnchors) {
            const float delta = line - anchor;
            if (std::fabs(delta) <= threshold && std::fabs(delta) < std::fabs(bestX)) {
                bestX = delta;
                offset.snappedX = true;
            }
        }
    }
    for (float line : yLines) {
        for (float anchor : yAnchors) {
            const float delta = line - anchor;
            if (std::fabs(delta) <= threshold && std::fabs(delta) < std::fabs(bestY)) {
                bestY = delta;
                offset.snappedY = true;
            }
        }
    }
    offset.dx = offset.snappedX ? bestX : 0.0f;
    offset.dy = offset.snappedY ? bestY : 0.0f;
    return offset;
}

TransformRect scaleRect(const TransformRect& rect, TransformHandle handle, float pointerX,
                        float pointerY, bool keepAspect, bool fromCenter) {
    if (handle == TransformHandle::None || handle == TransformHandle::Move) return rect;
    if (rect.w <= 0.0f || rect.h <= 0.0f) return rect;

    const float radians = rect.rotation * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(radians);
    const float sn = std::sin(radians);

    // Pointer relative to the rect centre, in the rect's local (unrotated) frame.
    const float dx = pointerX - rect.cx;
    const float dy = pointerY - rect.cy;
    const float lx = dx * cs + dy * sn;
    const float ly = -dx * sn + dy * cs;

    const float hw = rect.w * 0.5f;
    const float hh = rect.h * 0.5f;

    const bool left = handle == TransformHandle::NW || handle == TransformHandle::W ||
                      handle == TransformHandle::SW;
    const bool right = handle == TransformHandle::NE || handle == TransformHandle::E ||
                       handle == TransformHandle::SE;
    const bool top = handle == TransformHandle::NW || handle == TransformHandle::N ||
                     handle == TransformHandle::NE;
    const bool bottom = handle == TransformHandle::SW || handle == TransformHandle::S ||
                        handle == TransformHandle::SE;

    float newW = rect.w;
    float newH = rect.h;
    if (left) newW = hw - lx;
    else if (right) newW = lx + hw;
    if (top) newH = hh - ly;
    else if (bottom) newH = ly + hh;

    if (fromCenter) {
        if (left || right) newW = std::fabs(lx) * 2.0f;
        if (top || bottom) newH = std::fabs(ly) * 2.0f;
    }

    const float minSize = 4.0f;
    newW = std::max(newW, minSize);
    newH = std::max(newH, minSize);

    if (keepAspect && (left || right) && (top || bottom) && rect.w > 0.0f && rect.h > 0.0f) {
        const float aspect = rect.w / rect.h;
        if (newW / rect.w >= newH / rect.h)
            newH = newW / aspect;
        else
            newW = newH * aspect;
    }

    // Keep the opposite edge/corner where it was: shift the centre by half the growth.
    float localX = 0.0f;
    float localY = 0.0f;
    if (!fromCenter) {
        if (left) localX = hw - newW * 0.5f;
        else if (right) localX = -hw + newW * 0.5f;
        if (top) localY = hh - newH * 0.5f;
        else if (bottom) localY = -hh + newH * 0.5f;
    }

    TransformRect out = rect;
    out.w = newW;
    out.h = newH;
    out.cx = rect.cx + localX * cs - localY * sn;
    out.cy = rect.cy + localX * sn + localY * cs;
    return out;
}

} // namespace rona::core
