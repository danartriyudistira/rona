#include "nodes/core/node_registry.h"

#include <initializer_list>

namespace rona::core {
namespace {

void assignCategory(std::vector<NodeTypeSpec>& out, NodeCategory category,
                    std::initializer_list<const char*> types) {
    for (const char* type : types) {
        for (NodeTypeSpec& spec : out) {
            if (spec.type == type) {
                spec.category = category;
                break;
            }
        }
    }
}

void finalizeCategories(std::vector<NodeTypeSpec>& out) {
    assignCategory(out, NodeCategory::VisualEffect,
                   {"transform", "animation_transform", "blend", "bright_contrast", "colorize",
                    "fx_glitch", "trails", "kaleidoscope", "cloner", "audio_displace",
                    "color_map", "drop_shadow", "switcher"});
    assignCategory(out, NodeCategory::Visual3D,
                   {"mesh_primitive", "gltf_mesh", "material3d", "geo3d", "geo_instancer3d",
                    "camera3d", "light3d", "render3d"});
    assignCategory(out, NodeCategory::AudioInstrument,
                   {"oscillator", "audio_noise", "drum_player", "synth", "drum_synth",
                    "bassline_generator", "karplus_strong", "model_d", "metallic", "wavetable",
                    "media.audio", "clip_instrument"});
    assignCategory(out, NodeCategory::AudioEffect,
                   {"filter", "gain", "granulator", "stutter", "reverb", "multitap_delay",
                    "pumper", "transient_shaper"});
    assignCategory(out, NodeCategory::Utility,
                   {"timer", "math_op", "envelope", "lfo", "time_slider", "fft_audio",
                    "audio_output", "audio_mix", "audio_analyze", "output", "clip_output",
                    "frame", "container"});
    assignCategory(out, NodeCategory::Midi,
                   {"drum_sequencer", "bouncing_balls", "chorder", "arpeggiator", "note_echo",
                    "sequencer", "midi_in", "midi_layer", "midi_clip", "euclidean_sequencer",
                    "m185_sequencer", "midi_out", "midi_clock_out"});
}

} // namespace

NodeRegistry& NodeRegistry::instance() {
    static NodeRegistry registry;
    return registry;
}

void NodeRegistry::registerSpecModule(const char* moduleId, NodeSpecRegistrar registrar) {
    if (!registrar) return;
    for (const ModuleEntry& entry : modules_) {
        if (entry.registrar == registrar) return;
    }
    modules_.push_back(ModuleEntry{moduleId ? moduleId : "", registrar});
    built_ = false;
}

void NodeRegistry::rebuild() {
    specs_.clear();
    if (modules_.empty()) {
        // Kept explicit for first-use ordering: visual sources -> visual FX -> particles ->
        // audio instruments -> audio FX -> utility -> MIDI, matching the palette order.
        static constexpr const char* kBuiltinIds[] = {
            "visual.source", "visual.fx", "visual.3d", "visual.particles",
            "audio.instrument", "audio.fx", "utility", "midi"};
        const NodeSpecRegistrar kBuiltinFns[] = {
            registerVisualSourceNodeSpecs, registerVisualFxNodeSpecs,
            registerVisual3DNodeSpecs,     registerParticleNodeSpecs,
            registerAudioInstrumentNodeSpecs, registerAudioFxNodeSpecs,
            registerUtilityNodeSpecs,      registerMidiNodeSpecs};
        for (size_t i = 0; i < sizeof(kBuiltinFns) / sizeof(kBuiltinFns[0]); ++i)
            modules_.push_back(ModuleEntry{kBuiltinIds[i], kBuiltinFns[i]});
    }
    for (const ModuleEntry& entry : modules_) {
        if (entry.registrar) entry.registrar(specs_);
    }
    finalizeCategories(specs_);
    byType_.clear();
    byType_.reserve(specs_.size());
    for (const NodeTypeSpec& spec : specs_) byType_.emplace(spec.type, &spec);
    built_ = true;
}

const std::vector<NodeTypeSpec>& NodeRegistry::specs() {
    if (!built_) rebuild();
    return specs_;
}

const NodeTypeSpec* NodeRegistry::find(const std::string& type) {
    if (!built_) rebuild();
    const auto it = byType_.find(type);
    return it != byType_.end() ? it->second : nullptr;
}

} // namespace rona::core
