#pragma once

#include <algorithm>
#include <cmath>

#include "rona/domain/model.h"

namespace rona::core {

/// Final per-layer gain after the layer controls. The renderer and the audio engine both use
/// this result, so video and audio can never disagree about a fader, a gate or the
/// crossfader.
struct LayerGain {
    float video = 1.0f; ///< multiplies the layer's video opacity (already includes M/xfade)
    float audio = 1.0f; ///< multiplies the clip's audio (includes M, A, xfade, clip volume)
    float pan = 0.0f;   ///< -1 (left) .. +1 (right), layer pan + clip pan
};

/// Gain of one crossfader side at `position` (0 = A, 1 = B). None is always 1.
inline float crossfadeSideGain(CrossfadeSide side, float position, CrossfadeCurve curve) {
    if (side == CrossfadeSide::None) return 1.0f;
    float towards = side == CrossfadeSide::A ? 1.0f - position : position;
    if (curve == CrossfadeCurve::FullCentre) {
        const float doubled = towards * 2.0f;
        towards = doubled < 1.0f ? doubled : 1.0f;
    }
    return std::clamp(towards, 0.0f, 1.0f);
}

/// Linear gain of a clip's sample/audio-only gain (separate from layerGain, which also feeds
/// the layer MIDI instrument). 0 dB = unity.
inline float sampleGainLinear(float sampleGainDb) {
    return std::pow(10.0f, std::clamp(sampleGainDb, -60.0f, 24.0f) / 20.0f);
}

/// Gate is 0 for a bypassed layer, or for a non-solo layer while any layer is soloed.
inline LayerGain layerGain(const Layer& layer, const Crossfader& crossfader, float compMaster,
                           const Clip* activeClip, bool anySolo) {
    LayerGain gain;
    const bool gated = layer.bypass || (anySolo && !layer.solo);
    const float gate = gated ? 0.0f : 1.0f;
    const float xfade = crossfadeSideGain(layer.crossfade, crossfader.position, crossfader.curve);
    const float master = std::clamp(layer.master, 0.0f, 1.0f);
    const float volume = std::clamp(layer.volume, 0.0f, 1.0f);
    const float clipGain =
        activeClip ? std::pow(10.0f, activeClip->volume_db / 20.0f) : 1.0f;

    gain.video = gate * std::clamp(layer.opacity, 0.0f, 1.0f) * master * xfade * compMaster;
    gain.audio = gate * volume * master * xfade * compMaster * clipGain;
    gain.pan = std::clamp(layer.pan + (activeClip ? activeClip->pan : 0.0f), -1.0f, 1.0f);
    return gain;
}

/// Applies the layer's audio bus routing to a gain. Output 0 is the master (implicit, unity);
/// 1..N selects `buses[output - 1]`. Only audio volume and pan are affected: video does not
/// pass through audio buses. The composition master is still applied once by the engine.
inline LayerGain routeThroughAudioBus(const LayerGain& gain,
                                      const std::vector<AudioBus>& buses,
                                      size_t output) {
    if (output == 0 || output > buses.size()) return gain;
    const AudioBus& bus = buses[output - 1];
    LayerGain routed = gain;
    routed.audio *= bus.mute ? 0.0f : std::clamp(bus.volume, 0.0f, 1.0f);
    routed.pan = std::clamp(gain.pan + bus.pan, -1.0f, 1.0f);
    return routed;
}

} // namespace rona::core
