#pragma once

#include <optional>
#include <vector>

namespace rona::core {
struct Composition;
}

namespace rona::render {

/// The state the composition source draws each frame. Owned by the UI; the renderer
/// only reads it on the graphics thread.
struct MixState {
    const core::Composition* comp = nullptr;
    /// Active column per layer, or nullopt for an empty layer.
    std::vector<std::optional<size_t>> active;
    float master = 1.0f;
    double time = 0.0;
    float beat = 0.0f;
};

/// Sets the state the composition source renders. Pass nullptr to stop drawing it.
void setMixState(MixState* state);

/// The pixel size of the window the composition is displayed in. The renderer restores
/// the viewport to this after rendering into offscreen targets.
void setOutputSize(uint32_t width, uint32_t height);

} // namespace rona::render
