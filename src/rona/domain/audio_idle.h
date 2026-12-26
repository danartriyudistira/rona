#pragma once

namespace rona::core {

/// Inputs to the realtime AudioEngine idle fast-path decision. Kept as a pure value type
/// so the predicate can be unit-tested without Qt, OBS or a running audio thread.
struct AudioIdleInputs {
    /// True when an engine clip scene exists and has at least one audio clip.
    bool sceneHasClips = false;
    /// Layer synth/instrument tracks still need rendering (see layer_synth_engine.cpp).
    bool layerSynthNeedsRender = false;
    /// ASIO hardware queue is active (Windows).
    bool asioActive = false;
    /// Metronome clicks are enabled.
    bool metronomeEnabled = false;
    /// A preference test tone still has samples to emit.
    bool testTonePending = false;
    /// Node-graph producers have a pending scheduled start.
    bool nodeGraphPending = false;
    /// At least one node-graph producer slot is occupied.
    bool anyNodeProducer = false;
};

/// True when the audio callback may skip mixing, FFT and the libobs audio bus output for this
/// block (libobs then outputs silence on the bus). Kept equivalent to the pre-G5 inline
/// predicate; the layerSynthNeedsRender term is the f6dfa05 regression guard.
inline bool shouldSkipAudioBlock(const AudioIdleInputs& in) noexcept {
    return !in.sceneHasClips && !in.layerSynthNeedsRender && !in.asioActive &&
           !in.metronomeEnabled && !in.testTonePending && !in.nodeGraphPending &&
           !in.anyNodeProducer;
}

} // namespace rona::core
