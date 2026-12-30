// Soft-edge overlap calculation adapted from openVJ (GPL-3.0-or-later)
// crates/openvj-core/src/output.rs (OutputSetup::soft_edges, soft_edge_ramp).
#include "stage_mapping/soft_edge.h"

#include "stage_mapping/defaults.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

namespace rona::stage {
namespace {

struct Bounds {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

Bounds sliceInputBounds(const InputSelection& input) {
    if (input.mode == RegionMode::Polygon && input.polygon.size() >= 3) {
        Bounds b{input.polygon.front().x, input.polygon.front().y,
                 input.polygon.front().x, input.polygon.front().y};
        for (const Point2f& p : input.polygon) {
            b.x0 = std::min(b.x0, p.x);
            b.y0 = std::min(b.y0, p.y);
            b.x1 = std::max(b.x1, p.x);
            b.y1 = std::max(b.y1, p.y);
        }
        return b;
    }
    return Bounds{input.region.x, input.region.y, input.region.x + input.region.w,
                  input.region.y + input.region.h};
}

} // namespace

float softEdgeRamp(float x, float power, float luminance) {
    const float t = std::clamp(x, 0.0f, 1.0f);
    const float p = std::max(power, 0.01f);
    const float l = std::clamp(luminance, 0.0f, 1.0f);
    if (t < 0.5f) return l * std::pow(2.0f * t, p);
    return 1.0f - (1.0f - l) * std::pow(2.0f - 2.0f * t, p);
}

SoftEdgeMap computeSoftEdgeWidths(const StageProject& project) {
    SoftEdgeMap result;
    std::set<uint64_t> enabledScreens;
    for (const ScreenDef& screen : project.displays)
        if (screen.enabled) enabledScreens.insert(screen.id);

    // Solo slices replace every non-solo slice on their own screen in renderScreen, so
    // auto-overlap must only consider slices that will actually render on that screen.
    std::set<uint64_t> soloScreens;
    for (const SliceDef& slice : project.slices) {
        if (slice.enabled && !slice.input.bypass && slice.input.solo &&
            enabledScreens.find(slice.screenId) != enabledScreens.end())
            soloScreens.insert(slice.screenId);
    }

    struct Entry {
        uint64_t id = 0;
        bool eligible = false; // will render on its screen
        bool active = false;   // eligible + autoOverlap enabled on this slice
        Bounds box;
        SoftEdgeWidths widths;
    };
    std::vector<Entry> entries;
    entries.reserve(project.slices.size());
    for (const SliceDef& slice : project.slices) {
        Entry entry;
        entry.id = slice.id;
        const bool onScreen = enabledScreens.find(slice.screenId) != enabledScreens.end();
        entry.eligible = slice.enabled && onScreen && !slice.input.bypass &&
                         (!soloScreens.count(slice.screenId) || slice.input.solo);
        entry.active = entry.eligible && slice.output.blend.autoOverlap;
        entry.box = sliceInputBounds(slice.input);
        entries.push_back(entry);
    }

    const float eps = defaults::kSoftEdgeTouchEps;
    for (size_t i = 0; i < entries.size(); ++i) {
        Entry& a = entries[i];
        if (!a.active) continue;
        const float aw = std::max(a.box.x1 - a.box.x0, 1e-3f);
        const float ah = std::max(a.box.y1 - a.box.y0, 1e-3f);
        for (size_t j = 0; j < entries.size(); ++j) {
            // Manual-blend neighbours still count as overlap partners; only this slice's
            // autoOverlap flag decides whether its widths are derived automatically.
            if (i == j || !entries[j].eligible) continue;
            const Bounds& o = entries[j].box;
            const float x0 = std::max(a.box.x0, o.x0);
            const float y0 = std::max(a.box.y0, o.y0);
            const float x1 = std::min(a.box.x1, o.x1);
            const float y1 = std::min(a.box.y1, o.y1);
            const float w = x1 - x0;
            const float h = y1 - y0;
            if (w <= 0.0f || h <= 0.0f) continue;
            // The overlap must reach exactly one side of the slice to fade there; a
            // slice inside another, or two showing the same area, do not blend.
            auto side = [](bool loTouch, bool hiTouch, int lo, int hi) -> int {
                if (loTouch && !hiTouch) return lo;
                if (!loTouch && hiTouch) return hi;
                return -1;
            };
            const int horizontal =
                side(x0 <= a.box.x0 + eps, x1 >= a.box.x1 - eps, 0, 1);
            const int vertical = side(y0 <= a.box.y0 + eps, y1 >= a.box.y1 - eps, 2, 3);
            float* edges = &a.widths.left;
            // Match openVJ: side-by-side fades across overlap width, stacked across height.
            if (horizontal >= 0 && vertical < 0) {
                edges[horizontal] = std::max(edges[horizontal], w);
            } else if (horizontal < 0 && vertical >= 0) {
                edges[vertical] = std::max(edges[vertical], h);
            } else if (horizontal >= 0 && vertical >= 0) {
                if (w / aw <= h / ah)
                    edges[horizontal] = std::max(edges[horizontal], w);
                else
                    edges[vertical] = std::max(edges[vertical], h);
            }
        }
    }
    for (const Entry& entry : entries) {
        if (!entry.active) continue;
        // Clamp widths to valid normalized ranges.
        SoftEdgeWidths w = entry.widths;
        w.left = std::clamp(w.left, 0.0f, defaults::kMaxEdgeBlendWidth);
        w.right = std::clamp(w.right, 0.0f, defaults::kMaxEdgeBlendWidth);
        w.top = std::clamp(w.top, 0.0f, defaults::kMaxEdgeBlendWidth);
        w.bottom = std::clamp(w.bottom, 0.0f, defaults::kMaxEdgeBlendWidth);
        result[entry.id] = w;
    }
    return result;
}

} // namespace rona::stage
