#pragma once

#include <map>

#include "stage_mapping/source.h"
#include "stage_mapping/types.h"

namespace rona::stage {

struct CompositeStats {
    int layersDrawn = 0;
    int instances = 0;
    int uniqueSources = 0;
    /// Frames copied into the Stage canvas. Duplicate instances reuse the cached frame.
    int frameCopies = 0;
};

// Geometry helpers exposed so the GPU adapter evaluates exactly the same mapping math as
// the headless CPU compositor (quad homography, warp mesh, mask flattening).
std::array<float, 9> computeHomographyForQuad(const std::array<Point2f, 4>& quad);
std::array<float, 9> invertHomography3x3(const std::array<float, 9>& m);
Point2f applyHomography3x3(const std::array<float, 9>& h, float u, float v);
Point2f evaluateWarpOffset(const WarpMesh& mesh, float u, float v);
/// One warp-grid subdivision pass: insert a node between every adjacent pair (node count per
/// axis becomes 2*n-1) and bilinearly resample the control offsets, preserving the current warp
/// shape. An empty/invalid mesh starts from an identity 2x2 grid. Returns false when the grid is
/// already at `maxNodes` per axis (default 32, matching the editor spin boxes).
bool subdivideWarpMesh(WarpMesh& mesh, int maxNodes = 32);
std::vector<Point2f> flattenMaskPolygon(const MaskDef& mask);
bool maskVisibleAt(const MaskDef& mask, float u, float v);
bool pointInsidePolygon(const std::vector<Point2f>& poly, float x, float y);

/// Headless three-stage pipeline shared by Standalone and Embedded:
///   1. Stage Composition  -> renderStage()
///   2. Input Selection    -> handled per slice from the Stage raster
///   3. Output Transform   -> renderScreen()/renderDisplay()
class StageCompositor {
public:
    /// Tab 1 — Stage Composition canvas. `base` optionally provides a default input
    /// (Rona default or Test Card) stretched to fill the Stage canvas under the layers.
    Image renderStage(const StageProject& project, const SourceRuntime& sources,
                      const Image* base = nullptr) const;
    Image renderCanvas(const StageProject& project, const SourceRuntime& sources,
                       const Image* base = nullptr) const {
        return renderStage(project, sources, base);
    }

    /// Renders one Stage layer in isolation (same transform/crop/flip/opacity) so Input
    /// Selection can take directly from a layer via `useStageLayer`/`stageLayerId`.
    Image renderStageLayer(const StageProject& project, const SourceRuntime& sources,
                           uint64_t stageLayerId) const;

    /// Tab 2+3 — Input Selection from Stage and Output Transformation into one Screen.
    /// `calibration=true` draws editor guides; false is the clean live output.
    /// `layerRasters` supplies isolated layer rasters for slices with
    /// `input.useStageLayer`; when absent those slices fall back to the Stage raster.
    Image renderScreen(const StageProject& project, const Image& stageRaster,
                       const ScreenDef& screen, bool calibration,
                       const std::map<uint64_t, Image>* layerRasters = nullptr,
                       TestPatternMode mode = TestPatternMode::None) const;
    Image renderDisplay(const StageProject& project, const Image& stageRaster,
                        const DisplayDef& display, bool calibration,
                        TestPatternMode mode = TestPatternMode::None) const {
        return renderScreen(project, stageRaster, display, calibration, nullptr, mode);
    }

    const CompositeStats& lastStats() const { return stats_; }

private:
    mutable CompositeStats stats_;
};

/// Generates a full-raster color-bar test card for the Stage input.
Image makeTestCard(int width, int height);

/// Generates the WATCHOUT-style alignment chart used by TestPatternMode::Pattern:
/// dark field with high-frequency grid, major lines/center cross, circles and diagonals.
Image makeAlignmentChart(int width, int height);

/// Applies Screen opacity/brightness/contrast/RGB adjustments in-place.
void applyScreenAdjustments(Image& image, const ScreenAdjustments& adjustments);

} // namespace rona::stage
