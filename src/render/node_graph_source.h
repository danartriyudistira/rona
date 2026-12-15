#pragma once

namespace rona::render {

/// Registers the `rona_nodes` OBS source (Rona Nodes graph runtime).
void registerNodeGraphSource();

/// Forwards the clip-level Transform (including FFT / BPM / Timeline modulation) into a
/// `rona_nodes` source so vector shapes and patterns scale/rotate/translate inside the full
/// composition canvas without cropping or shrinking the canvas frame.
void setNodeGraphClipTransform(void* source, float posXNorm, float posYNorm, float scaleX,
                               float scaleY, float rotationDeg);

} // namespace rona::render
