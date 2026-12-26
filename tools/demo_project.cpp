// Generates the bundled RONA showcase / benchmark project
// (library/projects/Rona Demo V020.rona). Uses the same core model, node catalog, source
// families, effect catalog and dashboard serializers as the app so every graph compiles and
// every default parameter matches the runtime.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "extensions/effect/effect_catalog.h"
#include "extensions/source/source_catalog.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/midi/midi_macro.h"
#include "rona/domain/dashboard.h"
#include "rona/domain/model.h"
#include "rona/domain/modulation.h"
#include "rona/project/project.h"

using namespace rona::core;
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr double kBpm = 120.0;
constexpr int kWidth = 1920;
constexpr int kHeight = 1080;
constexpr int kColumns = 8;

uint64_t gNextId = 1;
uint64_t nextId() { return gNextId++; }

// --- Node graph helpers -----------------------------------------------------

NodeGraphNode& addNode(NodeGraph& g, uint32_t id, const char* type, float x, float y,
                       const json& overrides = json::object(),
                       const json& data = json::object()) {
    NodeGraphNode node;
    node.id = id;
    node.type = type;
    node.x = x;
    node.y = y;
    if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
    if (overrides.is_object()) {
        for (auto it = overrides.begin(); it != overrides.end(); ++it)
            node.params[it.key()] = it.value();
    }
    node.data = data.is_object() ? data : json::object();
    g.nodes.push_back(std::move(node));
    return g.nodes.back();
}

void wire(NodeGraph& g, uint32_t from, const char* fromPort, uint32_t to,
          const char* toPort) {
    g.cables.push_back(NodeGraphCable{from, fromPort, to, toPort});
}

void expose(NodeGraph& g, uint32_t node, const char* key) { g.setExposed(node, key, true); }

// --- Effect helpers ---------------------------------------------------------

Effect fx(const char* kind, const char* preset = "",
          const json& values = json::object()) {
    const EffectSpec* spec = findEffectSpec(kind);
    if (!spec) {
        std::fprintf(stderr, "unknown effect kind: %s\n", kind);
        std::exit(2);
    }
    Effect e = makeEffect(*spec, preset ? preset : "");
    if (values.is_object()) {
        for (auto it = values.begin(); it != values.end(); ++it) {
            if (e.params.count(it.key()) && it.value().is_number())
                e.params[it.key()].value = it.value().get<float>();
        }
    }
    return e;
}

void modulateEffectParam(Effect& e, const char* key, const ModConfig& cfg) {
    const EffectSpec* spec = findEffectSpec(e.kind);
    if (!spec) return;
    for (const EffectParamSpec& ps : spec->params) {
        if (ps.key != key) continue;
        Param& p = e.params[key];
        ModConfig c = cfg;
        c.base = p.value;
        c.min = ps.minimum;
        c.max = ps.maximum;
        if (c.mode == ModMode::Dashboard || c.mode == ModMode::ExternalControl) {
            if (c.modMin == 0.0f && c.modMax == 0.0f) {
                c.modMin = ps.minimum;
                c.modMax = ps.maximum;
            }
        }
        normalizeModConfigRange(c, ps.minimum, ps.maximum);
        p.mod_config = c;
        break;
    }
}

// --- ModConfig helpers ------------------------------------------------------

ModConfig bpmCfg(float paramMin, float paramMax, float lo, float hi, float beats = 2.0f,
                 ModShape shape = ModShape::Sine, float phase = 0.0f) {
    ModConfig c;
    c.mode = ModMode::BpmSync;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    c.beats = beats;
    c.shape = shape;
    c.phase = phase;
    return c;
}

ModConfig fftCfg(ModMode mode, int band, float paramMin, float paramMax, float lo, float hi,
                 float gain = 1.0f, float depth = 1.0f) {
    ModConfig c;
    c.mode = mode;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.band = band;
    c.gain = gain;
    c.depth = depth;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

ModConfig dashboardCfg(int index, float paramMin, float paramMax, float lo, float hi) {
    ModConfig c;
    c.mode = ModMode::Dashboard;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.dashboard = index;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

ModConfig timelineCfg(float paramMin, float paramMax, float lo, float hi,
                      float seconds = 4.0f, bool pingPong = true) {
    ModConfig c;
    c.mode = ModMode::Timeline;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.start = 0.0f;
    c.end = 1.0f;
    c.timelineSeconds = seconds;
    c.pingPong = pingPong;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

ModConfig envelopeCfg(float paramMin, float paramMax, float lo, float hi) {
    ModConfig c;
    c.mode = ModMode::Envelope;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.base = (paramMin + paramMax) * 0.5f;
    c.envelope = EnvelopeShape::Adsr;
    c.attack = 0.04f;
    c.decay = 0.35f;
    c.sustain = 0.55f;
    c.release = 0.6f;
    c.retrigger = true;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

ModConfig crossfaderCfg(float paramMin, float paramMax, float lo, float hi) {
    ModConfig c;
    c.mode = ModMode::CrossfaderPhase;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.start = 0.0f;
    c.end = 1.0f;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

ModConfig externalCfg(ExternalKind kind, int midiCc, const char* oscAddr, int dmx,
                      float paramMin, float paramMax, float lo, float hi) {
    ModConfig c;
    c.mode = ModMode::ExternalControl;
    c.min = paramMin;
    c.max = paramMax;
    c.modMin = lo;
    c.modMax = hi;
    c.external = kind;
    c.midiChannel = 0;
    c.midiCc = midiCc;
    c.oscAddress = oscAddr ? oscAddr : "/rona/slider";
    c.dmxChannel = dmx;
    c.depth = 1.0f;
    c.polarity = ModPolarity::Unipolar;
    return c;
}

// --- Clip helpers -----------------------------------------------------------

Clip baseClip(const std::string& name) {
    Clip c;
    c.id = nextId();
    c.name = name;
    c.play_mode = PlayMode::Loop;
    c.play_mode_away = PlayModeAway::Restart;
    c.transport_mode = 0;
    c.beats = 4.0f;
    return c;
}

Clip nodesClip(const std::string& name, const std::string& label, const NodeGraph& graph) {
    Clip c = baseClip(name);
    json settings{{"graph", graph.toJson()}, {"width", kWidth}, {"height", kHeight},
                  {"bpm", kBpm},          {"speed_percent", 100}};
    c.source = json{{"id", "rona_nodes"}, {"type", "obs"}, {"label", label},
                    {"settings", settings}};
    return c;
}

Clip familyClip(const std::string& familyId, const std::string& presetId,
                const std::string& nameOverride = "") {
    const SourceFamily* family = findSourceFamily(familyId);
    if (!family) {
        std::fprintf(stderr, "unknown source family: %s\n", familyId.c_str());
        std::exit(2);
    }
    Clip c = baseClip(nameOverride.empty() ? familyClipName(*family, presetId) : nameOverride);
    c.source = json{{"id", "rona_nodes"},
                    {"type", "obs"},
                    {"label", family->name},
                    {"settings", familySettings(*family, presetId, kBpm, kWidth, kHeight)}};
    return c;
}

Clip mediaClip(const std::string& name, const std::string& assetPath, double seconds,
               bool audioOnly = false) {
    Clip c = baseClip(name);
    c.source = json{{"id", "ffmpeg_source"},
                    {"type", "obs"},
                    {"label", audioOnly ? "Media Audio" : "Media Video"},
                    {"settings", json{{"is_local_file", true},
                                      {"local_file", assetPath},
                                      {"looping", true},
                                      {"hw_decode", !audioOnly}}}};
    c.media_secs = seconds;
    c.in_point = -1.0f;
    c.out_point = -1.0f;
    return c;
}

MidiClipNote note(int pitch, double start, double length, float velocity = 0.85f) {
    MidiClipNote n;
    n.pitch = pitch;
    n.start = start;
    n.length = length;
    n.velocity = velocity;
    n.chance = 1.0f;
    return n;
}

Clip midiClip(const std::string& name, const MidiClipData& data, int viewMode = 0) {
    Clip c = baseClip(name);
    c.source = makePureMidiClipSource();
    c.midi_clip = data;
    c.midi_clip.view_mode = viewMode;
    c.beats = data.length_beats;
    return c;
}

MidiMacroEnvelope macroEnv(const char* key,
                           std::vector<std::pair<double, float>> points) {
    MidiMacroEnvelope env;
    env.key = key;
    for (const auto& [beat, value] : points) {
        MidiMacroKeyframe kf;
        kf.beat = beat;
        kf.value = value;
        env.keyframes.push_back(kf);
    }
    normalizeMidiMacroEnvelope(env, 64.0f);
    return env;
}

void finalizeClip(Clip& clip) {
    if (clipSupportsNodeGraph(clip)) ensureClipGraph(clip);
    ensureClipTransformNode(clip);
}

LayerAudioFxSpec layerFx(const char* kind, const json& params = json::object(),
                         float mix = 1.0f) {
    LayerAudioFxSpec spec;
    spec.kind = kind;
    spec.params = params;
    spec.mix = mix;
    spec.enabled = true;
    return spec;
}

void setInstrument(Layer& layer, const std::string& kind, float gain = 0.8f) {
    layer.instrument.kind = kind;
    layer.instrument.gain = gain;
    layer.instrument.bypass = false;
    layer.instrument.params = json::object();
    if (const MidiMacroBindingTable* table = midiMacroBindings(kind)) {
        for (const MidiMacroBinding& binding : *table)
            layer.instrument.params[binding.key] = binding.defVal;
    }
}

void put(Layer& layer, int column, Clip clip) {
    layer.clips[static_cast<size_t>(column)] = std::move(clip);
}

// --- Dashboard --------------------------------------------------------------

DashboardControl textControl(uint64_t id, const std::string& text, float x, float y,
                             float w, float h, float fontSize, bool bold,
                             const std::string& color) {
    DashboardControl c;
    c.id = id;
    c.type = DashboardControlType::Text;
    c.label = "";
    c.text = text;
    c.x = x;
    c.y = y;
    c.width = w;
    c.height = h;
    c.font_size = fontSize;
    c.bold = bold;
    c.color = color;
    c.text_align = "left";
    return c;
}

DashboardControl rotaryControl(uint64_t id, const std::string& label, const std::string& color,
                               float x, float y, float w, float h, float value,
                               const std::vector<DashboardGroupBinding>& bindings) {
    DashboardControl c;
    c.id = id;
    c.type = DashboardControlType::Rotary;
    c.label = label;
    c.color = color;
    c.x = x;
    c.y = y;
    c.width = w;
    c.height = h;
    c.value = value;
    c.bindings = bindings;
    return c;
}

DashboardControl matrixControl(uint64_t id, const std::string& label, float x, float y,
                               float w, float h, int rows, int cols,
                               const std::vector<DashboardMatrixCell>& cells) {
    DashboardControl c;
    c.id = id;
    c.type = DashboardControlType::MatrixButton;
    c.label = label;
    c.color = "#FF4FA3";
    c.x = x;
    c.y = y;
    c.width = w;
    c.height = h;
    c.rows = rows;
    c.cols = cols;
    c.cells = cells;
    return c;
}

} // namespace

int main(int argc, char** argv) {
    bool listSpecs = false;
    bool listFamilies = false;
    std::string outPath;
    std::string assetsDir;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--list-specs") listSpecs = true;
        else if (arg == "--list-families") listFamilies = true;
        else if (arg == "--out" && i + 1 < argc) outPath = argv[++i];
        else if (arg == "--assets" && i + 1 < argc) assetsDir = argv[++i];
    }
    if (listSpecs) {
        for (const NodeTypeSpec& spec : nodeTypeSpecs()) {
            std::printf("%s|%s|%s|%s\n", spec.type.c_str(), spec.label.c_str(),
                        nodeCategoryLabel(spec.category), spec.hidden ? "hidden" : "shown");
            for (const NodePortSpec& in : spec.inputs)
                std::printf("  IN %s:%s\n", in.name.c_str(), nodePortTypeName(in.type));
            for (const NodePortSpec& out : spec.outputs)
                std::printf("  OUT %s:%s\n", out.name.c_str(), nodePortTypeName(out.type));
            for (const NodeParamSpec& p : spec.params) {
                std::printf("  P %s [%s] def=", p.key.c_str(), p.label.c_str());
                switch (p.type) {
                    case NodeParamSpec::Type::Float:
                        std::printf("%.4g range=[%.4g,%.4g]\n", p.default_value, p.minimum,
                                    p.maximum);
                        break;
                    case NodeParamSpec::Type::Bool:
                        std::printf("%s\n", p.default_bool ? "true" : "false");
                        break;
                    case NodeParamSpec::Type::Choice: {
                        std::printf("%s choices=", p.default_text.c_str());
                        for (const auto& c : p.choices) std::printf("%s,", c.c_str());
                        std::printf("\n");
                        break;
                    }
                    default: std::printf("%s\n", p.default_text.c_str());
                }
            }
        }
        return 0;
    }
    if (listFamilies) {
        for (const SourceFamily& f : sourceFamilies()) {
            std::printf("%s|%s|%s|%s|presets=", f.id.c_str(), f.name.c_str(),
                        f.section.c_str(), f.generator.c_str());
            for (const auto& p : f.presets) std::printf("%s,", p.id.c_str());
            std::printf("\n");
        }
        return 0;
    }

    if (assetsDir.empty()) {
        fs::path exe = fs::absolute(fs::path(argv[0])).parent_path();
        for (const fs::path& candidate :
             {fs::current_path() / "tools" / "demo_assets",
              exe / "tools" / "demo_assets",
              exe.parent_path().parent_path() / "tools" / "demo_assets"}) {
            if (fs::exists(candidate)) {
                assetsDir = candidate.string();
                break;
            }
        }
    }
    if (outPath.empty()) outPath = "library/projects/Rona Demo V020.rona";

    auto asset = [&](const char* name) -> std::string {
        const fs::path p = fs::absolute(fs::path(assetsDir) / name);
        if (!fs::exists(p)) {
            std::fprintf(stderr, "missing demo asset: %s\n", p.string().c_str());
            std::exit(2);
        }
        return p.lexically_normal().string();
    };
    const std::string pngPath = asset("rona-badge.png");
    const std::string glbPath = asset("rona-cube.glb");
    const std::string mp4Path = asset("rona-loop.mp4");
    const std::string wavPath = asset("rona-pulse.wav");

    Composition comp;
    comp.name = "Rona Demo V020";
    comp.width = kWidth;
    comp.height = kHeight;
    comp.bpm = static_cast<float>(kBpm);
    comp.launch_quantise = LaunchQuantise::Off;
    comp.reactivity = 1.0f;
    comp.master = 0.85f;
    comp.dashboard = {0.65f, 0.35f, 0.55f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f};
    comp.columns.resize(kColumns);

    const char* columnNames[kColumns] = {"1 · Start", "2 · Lift", "3 · Peak", "4 · Break",
                                         "5 · Build", "6 · Drop", "7 · Fill", "8 · Outro"};
    for (int c = 0; c < kColumns; ++c)
        comp.columns[static_cast<size_t>(c)].name = columnNames[c];

    comp.layers.resize(11);
    for (Layer& layer : comp.layers) layer.clips.resize(kColumns);

    // Groups: visuals + audio (Group effects stay passthrough by design).
    LayerGroup visualsGroup;
    visualsGroup.name = "Visuals";
    comp.groups.push_back(visualsGroup);
    LayerGroup audioGroup;
    audioGroup.name = "Audio";
    comp.groups.push_back(audioGroup);

    // Audio buses (layer audio_output is 1-based; 0 = Master).
    comp.audio_buses.push_back(AudioBus{"Music Bus", 0.85f, 0.0f, false});
    comp.audio_buses.push_back(AudioBus{"Rhythm Bus", 0.85f, 0.0f, false});
    comp.audio_buses.push_back(AudioBus{"Media Bus", 0.90f, 0.0f, false});
    // Composition master audio FX (audible glue on all layers).
    comp.audio_effects.push_back(layerFx(
        "reverb", json{{"room_size", 0.55f}, {"damp", 55.0f}, {"width", 80.0f},
                       {"wet", 0.07f}, {"dry", 0.98f}},
        1.0f));

    // =========================================================================
    // L0 — Video source families + clip FX + layer FX (G6 crossfade showcase)
    // =========================================================================
    {
        Layer& layer = comp.layers[0];
        layer.name = "1 · Video Sources & FX";
        layer.color = 1;
        layer.volume = 0.60f;
        layer.group = 0;
        layer.transition_secs = 0.6f;
        layer.effects.push_back(fx("bright_contrast", "punchy",
                                   json{{"brightness", 0.02f}, {"contrast", 1.06f},
                                        {"saturation", 1.10f}}));
        // Layer effect modulated by dashboard macro 1.
        modulateEffectParam(layer.effects.back(), "contrast",
                            dashboardCfg(1, 0.0f, 2.0f, 0.9f, 1.25f));

        struct Src {
            const char* family;
            const char* preset;
            const char* name;
            const char* fxKind;
            const char* fxPreset;
            float transition;
        };
        const Src sources[] = {
            {"color_field", "gradient-mint", "Solid / Gradient / Checker · Gradient Mint",
             "bloom", "subtle", -1.0f},
            {"lines", "pan-45", "Lines · 45 Degree Pan", "mirror", "horizontal", -1.0f},
            {"rings", "neon", "Rings · Neon", "colorize", "cold", -1.0f},
            {"spiral", "arm", "Spiral · Arm", "displace", "ripple", -1.0f},
            {"testcard", "full", "Test Card · Full", "rgb_delay", "subtle", -1.0f},
            {"strobe", "quarter", "Strobe · Quarter Beat", "colorize", "warm", -1.0f},
            {"noise", "fine", "Static · Fine", "bright_contrast", "punchy", -1.0f},
            {"text", "kinetic", "Text · Kinetic RONA", "drop_shadow", "neon_cyan", 0.9f},
        };
        for (int c = 0; c < 8; ++c) {
            Clip clip = familyClip(sources[c].family, sources[c].preset);
            clip.name = sources[c].name;
            clip.color = c + 1;
            clip.transition_secs = sources[c].transition;
            if (std::strcmp(sources[c].family, "text") == 0) {
                // Pre/post transform ordering: a tiny pre-transform blur and a post shadow.
                clip.effects.push_back(fx("blur", "tight", json{{"radius", 1.5f}}));
                clip.pre_transform_count = 1;
                clip.effects.push_back(fx("drop_shadow", "neon_cyan"));
                clip.scale_x = 92.0f;
                clip.scale_y = 92.0f;
                clip.rotation_z = -3.0f;
                // Pinned node parameter modulation (text amount follows BPM sync).
                ModConfig amountCfg =
                    bpmCfg(0.0f, 100.0f, 10.0f, 80.0f, 2.0f, ModShape::Sine);
                amountCfg.base = 40.0f;
                clip.modulation["param/1:amount"] = amountCfg;
            } else {
                clip.effects.push_back(fx(sources[c].fxKind, sources[c].fxPreset));
            }
            finalizeClip(clip);
            put(layer, c, std::move(clip));
        }
    }

    // =========================================================================
    // L1 — Generative families, hypercube + MIDI In, modular VFX/audio graph
    // =========================================================================
    {
        Layer& layer = comp.layers[1];
        layer.name = "2 · Generative & Modular";
        layer.color = 2;
        layer.volume = 0.60f;
        layer.blend = BlendMode::Screen;
        layer.group = 0;
        layer.transition_secs = 0.6f;
        struct Gen {
            const char* family;
            const char* preset;
            const char* name;
            const char* fxKind;
            const char* fxPreset;
        };
        const Gen gens[] = {
            {"parametric_3d", "torus-knot", "Parametric 3D · Torus Knot", "colorize", "cold"},
            {"particle_life", "classic", "Particle Life · Classic", "bloom", "subtle"},
            {"voronoi_plexus", "cyber-plexus", "Voronoi & Plexus · Cyber", "rgb_delay", "subtle"},
            {"metaballs", "mint-plasma", "Liquid Metaballs · Mint Plasma",
             "bright_contrast", "punchy"},
            {"reaction_diffusion", "coral-labyrinth", "Reaction Diffusion · Coral",
             "mirror", "quad"},
            {"lsystem_fractal", "sacred-superformula", "L-System & Superformula · Sacred",
             "kaleidoscope", "hex_prism"},
        };
        for (int c = 0; c < 6; ++c) {
            Clip clip = familyClip(gens[c].family, gens[c].preset, gens[c].name);
            clip.color = c + 1;
            clip.effects.push_back(fx(gens[c].fxKind, gens[c].fxPreset));
            if (c == 1) {
                // Bloom radius follows the clip FFT while the clip plays.
                modulateEffectParam(clip.effects.back(), "intensity",
                                    fftCfg(ModMode::ClipFft, 0, 0.0f, 3.0f, 0.35f, 1.0f));
            }
            finalizeClip(clip);
            put(layer, c, std::move(clip));
        }

        // C6 — Hyper Cube + MIDI In + Colorize (clip MIDI drives the visuals).
        {
            NodeGraph g;
            addNode(g, 1, "hypercube", 60, 80,
                    json{{"speed", 1.25f}, {"bpm_sync", true}, {"color", "#5DFF00"},
                         {"glow", 0.55f}, {"line_width", 2.4f}});
            addNode(g, 2, "midi_in", 60, 360, json{{"source", "clip"}});
            addNode(g, 3, "colorize", 400, 180,
                    json{{"color", "#80FFD2"}, {"amount", 0.35f}});
            addNode(g, 4, "output", 700, 180);
            wire(g, 1, "out", 3, "in");
            wire(g, 2, "env", 3, "amount");
            wire(g, 3, "out", 4, "in");
            expose(g, 1, "speed");
            Clip clip = nodesClip("Hyper Cube · MIDI In Modulation", "Hyper Cube", g);
            clip.color = 7;
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 4;
            for (int i = 0; i < 16; ++i)
                mc.notes.push_back(note(i % 4 == 0 ? 36 : 60 + (i % 6) * 2, i * 0.25, 0.18,
                                        0.9f));
            clip.midi_clip = mc;
            clip.effects.push_back(fx("rgb_delay", "subtle"));
            expose(g, 1, "glow");
            finalizeClip(clip);
            put(layer, 6, std::move(clip));
        }

        // C7 — Modular kitchen sink: VFX chain + audio chain + utility + Container pin.
        {
            NodeGraph g;
            addNode(g, 1, "color_field", 40, 60,
                    json{{"mode", "gradient"}, {"color_a", "#1A0B2E"}, {"color_b", "#0E4F52"},
                         {"angle", 35.0f}, {"speed", 0.15f}});
            addNode(g, 2, "shape", 40, 250,
                    json{{"shape", "circle"}, {"color", "#FF4FA3"}, {"size", 0.28f}});
            addNode(g, 3, "animation_transform", 280, 250,
                    json{{"scale", 105.0f}, {"opacity", 0.95f}});
            addNode(g, 4, "blend", 500, 120,
                    json{{"mode", "add"}, {"opacity", 0.92f}});
            addNode(g, 5, "fx_glitch", 720, 120,
                    json{{"mode", "rgb_glitch"}, {"amount", 0.35f}, {"speed", 1.1f}});
            addNode(g, 6, "trails", 940, 120,
                    json{{"mode", "motion_trails"}, {"decay", 0.80f}, {"echoes", 6.0f}});
            addNode(g, 7, "switcher", 1160, 120,
                    json{{"mode", "bpm_cycle"}, {"division", 2.0f}, {"transition", 0.4f}});
            addNode(g, 8, "color_map", 1380, 120,
                    json{{"mode", "gradient_map"}, {"shadow_color", "#0A0D14"},
                         {"mid_color", "#B18CFF"}, {"highlight_color", "#80FFD2"}});
            addNode(g, 9, "drop_shadow", 1600, 120,
                    json{{"offset_x", 2.5f}, {"offset_y", 3.5f}, {"blur", 5.0f},
                         {"opacity", 0.55f}});
            addNode(g, 10, "bright_contrast", 1820, 120,
                    json{{"contrast", 1.12f}, {"saturation", 1.15f}});
            addNode(g, 11, "colorize", 2040, 120,
                    json{{"color", "#80FFD2"}, {"amount", 0.22f}});
            addNode(g, 12, "output", 2260, 120);

            // Audio: oscillator -> filter -> [Container: gain] -> audio_mix <- audio_noise
            addNode(g, 21, "oscillator", 40, 520,
                    json{{"wave", "sine"}, {"freq", 110.0f}, {"gain", 0.10f}});
            addNode(g, 22, "filter", 280, 520, json{{"cutoff", 900.0f}});
            NodeGraph inner;
            addNode(inner, 51, "gain", 60, 80, json{{"gain", 0.35f}, {"pan", 0.0f}});
            expose(inner, 51, "gain");
            expose(inner, 51, "pan");
            addNode(g, 23, "container", 520, 520,
                    json{{"title", "Tone Container"}, {"color", "#4DA3FF"}},
                    json{{"graph", inner.toJson()},
                         {"inputs", json::array({{{"name", "in"}, {"type", "Audio"},
                                                  {"node", 51}, {"port", "in"}}})},
                         {"outputs", json::array({{{"name", "out"}, {"type", "Audio"},
                                                   {"node", 51}, {"port", "out"}}})}});
            addNode(g, 25, "audio_noise", 520, 700, json{{"gain", 0.02f}});
            addNode(g, 24, "audio_mix", 780, 580,
                    json{{"a_gain", 1.0f}, {"b_gain", 0.6f}});
            addNode(g, 26, "audio_analyze", 1020, 580,
                    json{{"band", "rms"}, {"sensitivity", 1.8f}, {"smoothing", 0.6f}});
            addNode(g, 33, "audio_output", 1260, 580, json{{"gain", 0.8f}});
            addNode(g, 27, "timer", 40, 800,
                    json{{"mode", "beats"}, {"speed", 1.0f}, {"length", 4.0f}});
            addNode(g, 28, "lfo", 280, 800,
                    json{{"wave", "sine"}, {"rate", 0.5f}, {"depth", 1.0f}});
            addNode(g, 29, "envelope", 520, 800,
                    json{{"attack", 0.05f}, {"decay", 0.25f}, {"sustain", 0.6f},
                         {"release", 0.5f}, {"beats", 2.0f}});
            addNode(g, 30, "math_op", 780, 800,
                    json{{"op", "multiply"}, {"scale", 1.0f}});
            addNode(g, 40, "frame", 20, -130,
                    json{{"title", "MODULAR VFX + AUDIO"}, {"color", "#3A7F6E"},
                         {"comment", "Semua modul VFX/utility/audio node dalam satu graph"}});

            wire(g, 2, "out", 3, "in");
            wire(g, 1, "out", 4, "a");
            wire(g, 3, "out", 4, "b");
            wire(g, 4, "out", 5, "in");
            wire(g, 5, "out", 6, "in");
            wire(g, 6, "out", 7, "in1");
            wire(g, 5, "out", 7, "in2");
            wire(g, 4, "out", 7, "in3");
            wire(g, 1, "out", 7, "in4");
            wire(g, 7, "out", 8, "in");
            wire(g, 8, "out", 9, "in");
            wire(g, 9, "out", 10, "in");
            wire(g, 10, "out", 11, "in");
            wire(g, 11, "out", 12, "in");
            wire(g, 26, "out", 5, "amount");
            wire(g, 29, "out", 9, "opacity");
            wire(g, 27, "out", 30, "a");
            wire(g, 28, "out", 30, "b");
            wire(g, 30, "out", 11, "amount");
            wire(g, 21, "out", 22, "in");
            wire(g, 22, "out", 23, "in");
            wire(g, 23, "out", 24, "a");
            wire(g, 25, "out", 24, "b");
            wire(g, 24, "out", 33, "in");
            wire(g, 24, "out", 26, "in");
            wire(g, 28, "out", 3, "pos_y");

            Clip clip = nodesClip("Modular · VFX + Audio + Container", "Modular VFX", g);
            clip.color = 8;
            // Container nested pin modulation (dashboard macro 0 -> nested gain).
            ModConfig gainCfg = dashboardCfg(0, 0.0f, 1.0f, 0.05f, 0.6f);
            gainCfg.base = 0.35f;
            clip.modulation["param/51:gain"] = gainCfg;
            clip.effects.push_back(fx("drop_shadow", "soft_black"));
            finalizeClip(clip);
            put(layer, 7, std::move(clip));
        }
    }

    // =========================================================================
    // L2 — The eight built-in Hybrid AV template families
    // =========================================================================
    {
        Layer& layer = comp.layers[2];
        layer.name = "3 · Hybrid AV Templates";
        layer.color = 3;
        layer.volume = 0.55f;
        layer.blend = BlendMode::Add;
        layer.group = 0;
        layer.transition_secs = 0.5f;
        struct Av {
            const char* family;
            const char* preset;
            const char* name;
            const char* fxKind;
            const char* fxPreset;
        };
        const Av avs[] = {
            {"drum_visual", "neon-beat", "Drum Visual · Neon Beat", "rgb_delay", "subtle"},
            {"euclidean_drums", "polyrhythm-808", "Euclidean Percussion · Polyrhythm 808",
             "bright_contrast", "punchy"},
            {"euclidean_gamelan", "pelog-bronze", "Euclidean Gamelan · Pelog Bronze",
             "bloom", "subtle"},
            {"acid_tunnel", "berlin-303", "Acid Model-D Tunnel · Berlin 303", "displace",
             "ripple"},
            {"wavetable_bass", "cyber-reese", "Wavetable Sub Bass · Cyber Reese", "colorize",
             "cold"},
            {"bassline_generator", "tech_house", "Bassline Generator · Tech House",
             "bright_contrast", "punchy"},
            {"physics_plucks", "karplus-waves", "Bouncing Plucks & Ribbon · Karplus Waves",
             "bloom", "subtle"},
            {"arp_superformula", "sacred-arp", "Berlin Arp Superformula · Sacred Arp",
             "colorize", "warm"},
        };
        for (int c = 0; c < 8; ++c) {
            Clip clip = familyClip(avs[c].family, avs[c].preset, avs[c].name);
            clip.color = c + 1;
            clip.effects.push_back(fx(avs[c].fxKind, avs[c].fxPreset));
            finalizeClip(clip);
            put(layer, c, std::move(clip));
        }
    }

    // =========================================================================
    // L3 — 3D Engine (mesh primitive, glTF, material, instancer, camera, lights)
    // =========================================================================
    {
        Layer& layer = comp.layers[3];
        layer.name = "4 · 3D Engine";
        layer.color = 4;
        layer.volume = 0.65f;
        layer.group = 0;
        layer.transition_secs = 0.5f;
        layer.blend = BlendMode::Screen;

        // C0 — Torus PBR + gradient environment.
        {
            NodeGraph g;
            addNode(g, 1, "color_field", 40, 40,
                    json{{"mode", "gradient"}, {"color_a", "#050810"}, {"color_b", "#16324A"},
                         {"angle", 90.0f}});
            addNode(g, 2, "mesh_primitive", 40, 260,
                    json{{"shape", "torus"}, {"size", 1.15f}, {"segments", 40.0f},
                         {"rings", 16.0f}});
            addNode(g, 3, "material3d", 260, 260,
                    json{{"color", "#6FFFE0"}, {"metallic", 0.65f}, {"roughness", 0.25f},
                         {"emission", 0.08f}});
            addNode(g, 4, "geo3d", 480, 260,
                    json{{"pos_z", 0.0f}, {"rot_x", 25.0f}, {"rot_y", 18.0f}});
            addNode(g, 5, "camera3d", 40, 480,
                    json{{"pos_y", 0.8f}, {"pos_z", 3.4f}, {"fov", 40.0f}});
            addNode(g, 6, "light3d", 260, 480,
                    json{{"type", "directional"}, {"color", "#FFFFFF"}, {"intensity", 2.2f},
                         {"dir_x", -0.3f}, {"dir_y", -0.5f}, {"dir_z", -0.8f}});
            addNode(g, 7, "light3d", 480, 480,
                    json{{"type", "point"}, {"color", "#80FFD2"}, {"intensity", 2.4f},
                         {"pos_x", -2.0f}, {"pos_y", 1.5f}, {"pos_z", 2.0f}});
            addNode(g, 8, "render3d", 700, 260,
                    json{{"clear_color", "#05070A"}, {"clear_alpha", 1.0f},
                         {"ambient", 0.25f}, {"exposure", 1.1f}, {"shadows", true},
                         {"tone_map", "aces"}});
            addNode(g, 9, "output", 920, 260);
            wire(g, 2, "out", 4, "mesh");
            wire(g, 3, "out", 4, "material");
            wire(g, 4, "out", 8, "geo1");
            wire(g, 6, "out", 8, "light1");
            wire(g, 7, "out", 8, "light2");
            wire(g, 5, "out", 8, "camera");
            wire(g, 1, "out", 8, "environment");
            wire(g, 8, "out", 9, "in");
            expose(g, 3, "color");
            expose(g, 8, "exposure");
            expose(g, 4, "rot_y");
            Clip clip = nodesClip("3D · Torus PBR + Environment", "3D Torus", g);
            clip.color = 1;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }

        // C1 — Instanced grid.
        {
            NodeGraph g;
            addNode(g, 1, "mesh_primitive", 40, 80,
                    json{{"shape", "box"}, {"size", 0.45f}});
            addNode(g, 2, "material3d", 260, 80,
                    json{{"color", "#FF4FA3"}, {"metallic", 0.55f}, {"roughness", 0.3f},
                         {"emission", 0.35f}});
            addNode(g, 3, "geo3d", 480, 80,
                    json{{"scale_x", 0.7f}, {"scale_y", 0.7f}, {"scale_z", 0.7f}});
            addNode(g, 4, "geo_instancer3d", 700, 80,
                    json{{"mode", "grid"}, {"count_x", 5.0f}, {"count_y", 5.0f},
                         {"spacing_x", 0.95f}, {"spacing_y", 0.95f}});
            addNode(g, 5, "camera3d", 40, 320,
                    json{{"pos_y", 2.2f}, {"pos_z", 4.6f}, {"fov", 42.0f}});
            addNode(g, 6, "light3d", 260, 320,
                    json{{"type", "directional"}, {"color", "#FFFFFF"}, {"intensity", 2.0f}});
            addNode(g, 7, "render3d", 920, 80,
                    json{{"clear_color", "#070A12"}, {"clear_alpha", 1.0f}, {"ambient", 0.3f}});
            addNode(g, 8, "output", 1140, 80);
            wire(g, 1, "out", 3, "mesh");
            wire(g, 2, "out", 3, "material");
            wire(g, 3, "out", 4, "geometry");
            wire(g, 4, "out", 7, "geo1");
            wire(g, 6, "out", 7, "light1");
            wire(g, 5, "out", 7, "camera");
            wire(g, 7, "out", 8, "in");
            Clip clip = nodesClip("3D · Instanced Grid", "3D Instancer", g);
            clip.color = 2;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }

        // C2 — glTF / GLB mesh.
        {
            NodeGraph g;
            addNode(g, 1, "color_field", 40, 40,
                    json{{"mode", "gradient"}, {"color_a", "#0B0F14"}, {"color_b", "#1D3B53"},
                         {"angle", 120.0f}});
            addNode(g, 2, "gltf_mesh", 40, 260,
                    json{{"path", glbPath}, {"animation", -1.0f}, {"color", "#FFFFFF"},
                         {"metallic", 0.65f}, {"roughness", 0.28f}, {"emission", 0.12f}});
            addNode(g, 3, "geo3d", 300, 260,
                    json{{"rot_x", -12.0f}, {"rot_y", 28.0f}, {"scale", 1.0f}});
            addNode(g, 4, "camera3d", 40, 500,
                    json{{"pos_y", 0.6f}, {"pos_z", 3.0f}, {"fov", 40.0f}});
            addNode(g, 5, "light3d", 300, 500,
                    json{{"type", "point"}, {"color", "#FFD166"}, {"intensity", 1.8f},
                         {"pos_x", -1.5f}, {"pos_y", 1.4f}, {"pos_z", 2.2f}});
            addNode(g, 6, "light3d", 520, 500,
                    json{{"type", "point"}, {"color", "#80FFD2"}, {"intensity", 1.2f},
                         {"pos_x", 1.5f}, {"pos_y", 0.5f}, {"pos_z", 2.0f}});
            addNode(g, 7, "render3d", 540, 260,
                    json{{"clear_color", "#0B0F14"}, {"clear_alpha", 1.0f}, {"ambient", 0.28f}});
            addNode(g, 8, "output", 780, 260);
            wire(g, 2, "out", 3, "mesh");
            wire(g, 2, "material", 3, "material");
            wire(g, 3, "out", 7, "geo1");
            wire(g, 5, "out", 7, "light1");
            wire(g, 6, "out", 7, "light2");
            wire(g, 4, "out", 7, "camera");
            wire(g, 1, "out", 7, "environment");
            wire(g, 7, "out", 8, "in");
            expose(g, 2, "emission");
            expose(g, 2, "metallic");
            Clip clip = nodesClip("3D · glTF Mesh (embedded GLB)", "3D glTF", g);
            clip.color = 3;
            clip.effects.push_back(fx("rgb_delay", "subtle"));
            finalizeClip(clip);
            put(layer, 2, std::move(clip));
        }

        // C3 — Two geometries + VFX blend/mask.
        {
            NodeGraph g;
            addNode(g, 1, "mesh_primitive", 40, 60,
                    json{{"shape", "torus"}, {"size", 0.9f}});
            addNode(g, 2, "material3d", 240, 60,
                    json{{"color", "#FFD166"}, {"metallic", 0.4f}, {"roughness", 0.35f},
                         {"emission", 0.2f}});
            addNode(g, 3, "geo3d", 440, 60, json{{"pos_x", -0.7f}, {"rot_x", 30.0f}});
            addNode(g, 4, "mesh_primitive", 40, 260,
                    json{{"shape", "sphere"}, {"size", 0.55f}});
            addNode(g, 5, "material3d", 240, 260,
                    json{{"color", "#7C5CFF"}, {"metallic", 0.7f}, {"roughness", 0.2f},
                         {"emission", 0.3f}});
            addNode(g, 6, "geo3d", 440, 260, json{{"pos_x", 0.8f}, {"pos_y", 0.2f}});
            addNode(g, 7, "camera3d", 40, 480,
                    json{{"pos_z", 3.8f}, {"fov", 42.0f}});
            addNode(g, 8, "light3d", 240, 480,
                    json{{"type", "directional"}, {"color", "#FFFFFF"}, {"intensity", 2.0f}});
            addNode(g, 9, "render3d", 700, 120,
                    json{{"clear_color", "#090B18"}, {"clear_alpha", 1.0f}, {"ambient", 0.3f}});
            addNode(g, 10, "color_field", 700, 360,
                    json{{"mode", "gradient"}, {"color_a", "#1B0B2E"}, {"color_b", "#3A0F2E"},
                         {"angle", 60.0f}});
            addNode(g, 11, "blend", 960, 220,
                    json{{"mode", "screen"}, {"opacity", 0.55f}, {"mask_shape", "none"},
                         {"mask_scope", "output"}});
            addNode(g, 12, "output", 1180, 220);
            wire(g, 1, "out", 3, "mesh");
            wire(g, 2, "out", 3, "material");
            wire(g, 4, "out", 6, "mesh");
            wire(g, 5, "out", 6, "material");
            wire(g, 3, "out", 9, "geo1");
            wire(g, 6, "out", 9, "geo2");
            wire(g, 8, "out", 9, "light1");
            wire(g, 7, "out", 9, "camera");
            wire(g, 9, "out", 11, "a");
            wire(g, 10, "out", 11, "b");
            wire(g, 11, "out", 12, "in");
            Clip clip = nodesClip("3D · Blend + Mask", "3D Blend", g);
            clip.color = 4;
            clip.effects.push_back(fx("colorize", "cold"));
            finalizeClip(clip);
            put(layer, 3, std::move(clip));
        }

        // C4 — 3D render -> animation transform -> output.
        {
            NodeGraph g;
            addNode(g, 1, "mesh_primitive", 40, 80,
                    json{{"shape", "cylinder"}, {"size", 1.1f}});
            addNode(g, 2, "material3d", 260, 80,
                    json{{"color", "#80FFD2"}, {"metallic", 0.2f}, {"roughness", 0.5f},
                         {"emission", 0.45f}});
            addNode(g, 3, "geo3d", 480, 80, json{{"rot_z", 22.0f}});
            addNode(g, 4, "camera3d", 40, 320,
                    json{{"pos_y", 0.4f}, {"pos_z", 3.2f}, {"fov", 42.0f}});
            addNode(g, 5, "light3d", 260, 320,
                    json{{"type", "spot"}, {"color", "#FFFFFF"}, {"intensity", 2.6f},
                         {"pos_x", 2.0f}, {"pos_y", 2.5f}, {"pos_z", 3.0f}});
            addNode(g, 6, "render3d", 700, 80,
                    json{{"clear_color", "#05070A"}, {"clear_alpha", 0.0f}, {"ambient", 0.25f}});
            addNode(g, 7, "animation_transform", 920, 80,
                    json{{"scale", 82.0f}, {"opacity", 1.0f}});
            addNode(g, 8, "output", 1140, 80);
            wire(g, 1, "out", 3, "mesh");
            wire(g, 2, "out", 3, "material");
            wire(g, 3, "out", 6, "geo1");
            wire(g, 5, "out", 6, "light1");
            wire(g, 4, "out", 6, "camera");
            wire(g, 6, "out", 7, "in");
            wire(g, 7, "out", 8, "in");
            // Animation Transform follows the dashboard macro 2 for rotation.
            ModConfig rot = dashboardCfg(2, -180.0f, 180.0f, -30.0f, 30.0f);
            rot.base = 0.0f;
            Clip clip = nodesClip("3D · Animated Transform", "3D Animated", g);
            clip.color = 5;
            clip.modulation["param/7:rotation"] = rot;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 4, std::move(clip));
        }
    }

    // =========================================================================
    // L4 — Media (MP4/WAV), Website inline code, SVG, Image, FX order, Analyzer,
    //      Container pinned FX
    // =========================================================================
    {
        Layer& layer = comp.layers[4];
        layer.name = "5 · Media, Web & Containers";
        layer.color = 5;
        layer.volume = 0.55f;
        layer.blend = BlendMode::Screen;
        layer.group = 0;
        layer.audio_output = 3; // Media Bus
        layer.transition_secs = 0.5f;
        // C0 — MP4 video + embedded audio.
        {
            Clip clip = mediaClip("Media · Video + Audio (MP4)", mp4Path, 4.0);
            clip.color = 1;
            clip.effects.push_back(fx("colorize", "cold", json{{"strength", 0.35f}}));
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }

        // C1 — Inline Website code (offline, no external page file).
        {
            Clip clip = baseClip("Website · Inline Code");
            clip.color = 2;
            const char* html = R"HTML(<div class="stage">
  <div class="badge">RONA</div>
  <div class="sub">WEBSITE SOURCE · INLINE HTML / CSS / JS</div>
  <div class="bar"><i id="fill"></i></div>
  <div class="clock" id="clock">--:--:--</div>
</div>)HTML";
            const char* css = R"CSS(html,body{margin:0;height:100%;background:#0A0F14;overflow:hidden;font-family:"Helvetica Neue",sans-serif;color:#E8FFF8}
.stage{height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:18px;background:radial-gradient(circle at 50% 38%,#123c36 0%,#081014 62%)}
.badge{font-size:132px;font-weight:800;letter-spacing:18px;color:#80FFD2;text-shadow:0 0 34px rgba(128,255,210,.55)}
.sub{font-size:17px;letter-spacing:5px;color:#8EA3A0}
.bar{width:52%;height:10px;border-radius:6px;background:#18272B;overflow:hidden}
.bar i{display:block;height:100%;width:0%;background:linear-gradient(90deg,#80FFD2,#FF4FA3);transition:width .12s linear}
.clock{font-size:20px;letter-spacing:4px;color:#FFD166})CSS";
            const char* js = R"JS(const fill=document.getElementById('fill');const clock=document.getElementById('clock');
function tick(){const now=new Date();const t=now.getMilliseconds()/1000;
fill.style.width=(30+55*Math.abs(Math.sin(now.getTime()/900)))+'%';
clock.textContent=now.toLocaleTimeString()+' · '+Math.round(60*Math.abs(Math.sin(now.getTime()/600)))+' BPM';}
setInterval(tick,80);tick();console.log('RONA demo website source running');)JS";
            clip.source = json{
                {"id", "browser_source"},
                {"type", "obs"},
                {"label", "Inline Website"},
                {"settings",
                 json{{"mode", "code"},
                      {"code", json{{"html", html}, {"css", css}, {"js", js}}},
                      {"code_token", "rona-demo-v020"},
                      {"code_version", 1},
                      {"url", ""},
                      {"local_file", false},
                      {"width", kWidth},
                      {"height", kHeight},
                      {"fps_custom", false},
                      {"fps", 30},
                      {"shutdown_when_not_visible", true},
                      {"restart_when_active", true},
                      {"reroute_audio", false}}}};
            clip.effects.push_back(fx("drop_shadow", "neon_cyan"));
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }

        // C2 — SVG node with embedded document + BPM opacity modulation.
        {
            NodeGraph g;
            const char* svgDoc =
                "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1280 720\">"
                "<rect width=\"1280\" height=\"720\" fill=\"#0B1014\"/>"
                "<circle cx=\"640\" cy=\"360\" r=\"210\" fill=\"#102E2A\" stroke=\"#80FFD2\" stroke-width=\"14\"/>"
                "<circle cx=\"640\" cy=\"360\" r=\"120\" fill=\"none\" stroke=\"#FF2E93\" stroke-width=\"8\" stroke-dasharray=\"34 18\"/>"
                "<text x=\"640\" y=\"382\" text-anchor=\"middle\" font-family=\"Helvetica Neue\" font-size=\"82\" font-weight=\"700\" fill=\"#80FFD2\" letter-spacing=\"10\">RONA</text>"
                "<text x=\"640\" y=\"612\" text-anchor=\"middle\" font-family=\"Helvetica Neue\" font-size=\"28\" fill=\"#9AA8A6\" letter-spacing=\"6\">SVG NODE · LIVE VECTOR</text>"
                "</svg>";
            addNode(g, 1, "svg", 80, 80, json{{"fit", "contain"}, {"opacity", 1.0f}},
                    json{{"svg_document", svgDoc}});
            addNode(g, 2, "output", 460, 120);
            wire(g, 1, "out", 2, "in");
            expose(g, 1, "opacity");
            Clip clip = nodesClip("SVG · Live Vector (opacity BPM mod)", "SVG", g);
            clip.color = 3;
            ModConfig op = bpmCfg(0.0f, 1.0f, 0.35f, 1.0f, 2.0f, ModShape::Sine);
            op.base = 1.0f;
            clip.modulation["param/1:opacity"] = op;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 2, std::move(clip));
        }

        // C3 — Image node (packaged PNG) + drop shadow / mask.
        {
            NodeGraph g;
            addNode(g, 1, "image", 80, 80, json{{"fit", "contain"}},
                    json{{"path", pngPath}});
            addNode(g, 2, "output", 460, 120);
            wire(g, 1, "out", 2, "in");
            Clip clip = nodesClip("Image · Packaged PNG Badge", "Image", g);
            clip.color = 4;
            clip.scale_x = 78.0f;
            clip.scale_y = 78.0f;
            clip.effects.push_back(fx("drop_shadow", "neon_pink"));
            clip.effects.push_back(fx("mask", "rectangle",
                                      json{{"size", 88.0f}, {"feather", 10.0f}}));
            finalizeClip(clip);
            put(layer, 3, std::move(clip));
        }

        // C4 — Media clip with pre-transform blur + transform + post effects.
        {
            Clip clip = mediaClip("Media · Pre/Post FX Order", mp4Path, 4.0);
            clip.color = 5;
            clip.scale_x = 62.0f;
            clip.scale_y = 62.0f;
            clip.pos_x = 18.0f;
            clip.pos_y = 10.0f;
            clip.rotation_z = 4.0f;
            clip.effects.push_back(fx("blur", "soft", json{{"radius", 3.0f}}));
            clip.pre_transform_count = 1;
            clip.effects.push_back(fx("bright_contrast", "punchy"));
            clip.effects.push_back(fx("drop_shadow", "soft_black"));
            // Clip-level opacity modulation via BPM sync.
            ModConfig op;
            op.mode = ModMode::BpmSync;
            op.min = 0.0f;
            op.max = 1.0f;
            op.modMin = 0.72f;
            op.modMax = 1.0f;
            op.base = 0.9f;
            op.beats = 4.0f;
            op.shape = ModShape::Sine;
            op.depth = 1.0f;
            op.polarity = ModPolarity::Unipolar;
            clip.modulation["video/opacity"] = op;
            finalizeClip(clip);
            put(layer, 4, std::move(clip));
        }

        // C5 — WAV audio loop (audio-only media clip).
        {
            Clip clip = mediaClip("Audio · WAV Loop (Pulse 120 BPM)", wavPath, 2.0, true);
            clip.color = 6;
            clip.volume_db = -3.0f;
            finalizeClip(clip);
            put(layer, 5, std::move(clip));
        }

        // C6 — Audio Analyzer visualizer (FFT driven, follows music on the Master).
        {
            NodeGraph g;
            addNode(g, 1, "audio_analyzer", 80, 80,
                    json{{"style", "bars"}, {"bands", 40.0f}, {"gradient", "prism"},
                         {"peaks", true}, {"mirror", "center"}, {"bar_gap", 0.14f},
                         {"background", "#07090B"}, {"background_opacity", 1.0f}});
            addNode(g, 2, "output", 460, 120);
            wire(g, 1, "out", 2, "in");
            expose(g, 1, "sensitivity");
            Clip clip = nodesClip("Audio Analyzer · Master FFT", "Audio Analyzer", g);
            clip.color = 7;
            ModConfig sens = dashboardCfg(3, 0.25f, 4.0f, 0.6f, 2.2f);
            sens.base = 1.0f;
            clip.modulation["param/1:sensitivity"] = sens;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 6, std::move(clip));
        }

        // C7 — Container with nested exposed pins (Clip panel parameters + param_patch).
        {
            NodeGraph g;
            addNode(g, 1, "color_field", 40, 120,
                    json{{"mode", "gradient"}, {"color_a", "#2B0B3A"}, {"color_b", "#FF4FA3"},
                         {"angle", 45.0f}, {"speed", 0.2f}});
            NodeGraph inner;
            addNode(inner, 11, "bright_contrast", 80, 80,
                    json{{"brightness", 0.06f}, {"contrast", 1.25f}, {"saturation", 1.15f},
                         {"hue", 8.0f}});
            addNode(inner, 12, "colorize", 360, 80,
                    json{{"color", "#FF4FA3"}, {"amount", 0.30f}, {"brightness", 1.0f}});
            wire(inner, 11, "out", 12, "in");
            expose(inner, 11, "contrast");
            expose(inner, 11, "brightness");
            expose(inner, 12, "amount");
            addNode(g, 2, "container", 340, 120,
                    json{{"title", "Color Grade Container"}, {"color", "#4DA3FF"}},
                    json{{"graph", inner.toJson()},
                         {"collapsed", false},
                         {"inputs", json::array({{{"name", "in"}, {"type", "Texture"},
                                                  {"node", 11}, {"port", "in"}}})},
                         {"outputs", json::array({{{"name", "out"}, {"type", "Texture"},
                                                   {"node", 12}, {"port", "out"}}})}});
            addNode(g, 3, "output", 660, 160);
            wire(g, 1, "out", 2, "in");
            wire(g, 2, "out", 3, "in");
            Clip clip = nodesClip("Container · Nested Pinned Params", "Container", g);
            clip.color = 8;
            // Nested pinned parameters modulated by dashboard macros 2 and timeline.
            ModConfig contrast = dashboardCfg(2, 0.0f, 2.0f, 0.9f, 1.5f);
            contrast.base = 1.25f;
            clip.modulation["param/11:contrast"] = contrast;
            ModConfig amount = timelineCfg(0.0f, 1.0f, 0.1f, 0.6f, 6.0f, true);
            amount.base = 0.3f;
            clip.modulation["param/12:amount"] = amount;
            clip.effects.push_back(fx("drop_shadow", "neon_pink"));
            finalizeClip(clip);
            put(layer, 7, std::move(clip));
        }
    }

    // =========================================================================
    // L5 — Poly Synth (Layer Instrument + MIDI Clip + Synth Macro envelopes)
    // =========================================================================
    {
        Layer& layer = comp.layers[5];
        layer.name = "6 · Poly Synth (MIDI Macros)";
        layer.color = 1;
        layer.group = 1;
        layer.audio_output = 1; // Music Bus
        layer.volume = 0.55f;
        layer.pan = -0.12f;
        layer.transition_secs = 0.25f;
        setInstrument(layer, "poly_synth", 0.65f);
        layer.audio_effects.push_back(layerFx(
            "reverb", json{{"room_size", 0.72f}, {"damp", 45.0f}, {"width", 85.0f},
                           {"wet", 0.26f}, {"dry", 0.9f}}));
        layer.audio_effects.push_back(layerFx(
            "multitap_delay", json{{"sync_mode", "bpm_sync"}, {"interval", "8n"},
                                   {"taps", 3.0f}, {"feedback", 0.42f}, {"wet", 0.22f},
                                   {"dry", 0.9f}}));

        // C0 — Lead arp with Synth Macro envelopes (Cutoff + Release).
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            mc.scale_enabled = true;
            mc.scale_root = 0;
            mc.scale_mode = 1;
            const int arp[] = {60, 63, 67, 70, 72, 70, 67, 63};
            for (int i = 0; i < 32; ++i) {
                const int idx = i % 8;
                const float vel = 0.82f + (i % 4 == 0 ? 0.14f : 0.0f);
                mc.notes.push_back(
                    note(arp[idx] + (i / 8 >= 2 ? 12 : 0), i * 0.25, 0.21f, vel));
            }
            mc.synth_macro_envelopes.push_back(macroEnv(
                "cutoff", {{0.0, 0.18f}, {2.0, 0.55f}, {4.0, 0.9f}, {6.0, 0.45f},
                           {8.0, 0.18f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("release", {{0.0, 0.1f}, {4.0, 0.35f}, {8.0, 0.12f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("drive", {{0.0, 0.1f}, {4.0, 0.6f}, {8.0, 0.15f}}));
            Clip clip = midiClip("Poly · Lead Arp + Synth Macro Envelopes", mc);
            clip.color = 1;
            clip.effects.push_back(fx("bloom", "subtle"));
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        // C1 — Chord stabs.
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int chords[4][3] = {{60, 63, 67}, {56, 60, 63}, {63, 67, 70}, {58, 62, 65}};
            for (int bar = 0; bar < 4; ++bar) {
                for (int hit = 0; hit < 2; ++hit) {
                    const double start = bar * 2.0 + hit * 1.0 + 0.5;
                    for (int k = 0; k < 3; ++k)
                        mc.notes.push_back(note(chords[bar][k] + 12, start, 0.38f,
                                                hit == 0 ? 0.9f : 0.72f));
                }
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("cutoff", {{0.0, 0.35f}, {3.0, 0.8f}, {5.0, 0.4f}, {8.0, 0.35f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("resonance", {{0.0, 0.2f}, {4.0, 0.6f}, {8.0, 0.25f}}));
            Clip clip = midiClip("Poly · Chord Stabs", mc);
            clip.color = 2;
            clip.effects.push_back(fx("bright_contrast", "punchy"));
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
        // C2 — Slow pad.
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int notes[] = {48, 55, 60, 63, 58, 62, 65, 67};
            for (int i = 0; i < 8; ++i)
                mc.notes.push_back(note(notes[i] + 12, i * 1.0, 1.8, 0.6f));
            mc.synth_macro_envelopes.push_back(
                macroEnv("cutoff", {{0.0, 0.25f}, {4.0, 0.65f}, {8.0, 0.3f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("env_mod", {{0.0, 0.4f}, {4.0, 0.85f}, {8.0, 0.4f}}));
            Clip clip = midiClip("Poly · Slow Pad", mc);
            clip.color = 3;
            finalizeClip(clip);
            put(layer, 2, std::move(clip));
        }
        // C3 — Octave run.
        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 8;
            for (int i = 0; i < 32; ++i)
                mc.notes.push_back(note(60 + (i % 8) * 2 + ((i / 8) % 2) * 12, i * 0.125,
                                        0.1, 0.76f));
            mc.synth_macro_envelopes.push_back(macroEnv("cutoff", {{0.0, 0.5f}, {4.0, 0.95f}}));
            Clip clip = midiClip("Poly · Octave Runs", mc);
            clip.color = 4;
            finalizeClip(clip);
            put(layer, 3, std::move(clip));
        }
    }

    // =========================================================================
    // L6 — Model-D Bass (Pumper + Transient Shaper)
    // =========================================================================
    {
        Layer& layer = comp.layers[6];
        layer.name = "7 · Model-D Bass";
        layer.color = 2;
        layer.group = 1;
        layer.audio_output = 2; // Rhythm Bus
        layer.volume = 0.55f;
        layer.transition_secs = 0.2f;
        setInstrument(layer, "model_d", 0.62f);
        layer.audio_effects.push_back(layerFx(
            "pumper", json{{"interval", "4n"}, {"amount", 0.62f}, {"length", 0.34f},
                           {"attack", 0.04f}, {"curve", -0.4f}}));
        layer.audio_effects.push_back(layerFx(
            "transient_shaper", json{{"attack", 0.35f}, {"sustain", 0.2f}, {"speed", 1.0f}}));

        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int bass[] = {36, 36, 39, 36, 36, 43, 41, 39};
            for (int i = 0; i < 32; ++i) {
                if (i % 8 == 3 || i % 8 == 7) continue;
                const int idx = (i / 4) % 8;
                mc.notes.push_back(
                    note(bass[idx], i * 0.25, 0.2f, i % 4 == 0 ? 0.95f : 0.78f));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("cutoff", {{0.0, 0.25f}, {2.0, 0.7f}, {4.0, 0.35f}, {6.0, 0.8f},
                                    {8.0, 0.25f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("filter_drive", {{0.0, 0.15f}, {4.0, 0.55f}, {8.0, 0.2f}}));
            Clip clip = midiClip("Model-D · Rolling Bassline", mc);
            clip.color = 1;
            clip.effects.push_back(fx("displace", "waves"));
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 8;
            const int acid[] = {36, 48, 36, 43, 36, 48, 39, 36,
                                36, 46, 36, 43, 41, 36, 39, 36};
            for (int i = 0; i < 32; ++i)
                mc.notes.push_back(
                    note(acid[i % 16], i * 0.25, 0.18f, i % 4 == 0 ? 0.92f : 0.7f));
            mc.synth_macro_envelopes.push_back(
                macroEnv("cutoff", {{0.0, 0.2f}, {1.0, 0.85f}, {2.0, 0.3f}, {3.0, 0.95f},
                                    {4.0, 0.25f}, {6.0, 0.9f}, {8.0, 0.2f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("resonance", {{0.0, 0.35f}, {4.0, 0.75f}, {8.0, 0.4f}}));
            Clip clip = midiClip("Model-D · Acid Line", mc);
            clip.color = 2;
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 4;
            const int sub[] = {33, 33, 31, 31};
            for (int i = 0; i < 4; ++i)
                mc.notes.push_back(note(sub[i], i * 1.0, 0.92, 0.85f));
            mc.synth_macro_envelopes.push_back(macroEnv("cutoff", {{0.0, 0.12f}, {4.0, 0.35f}}));
            Clip clip = midiClip("Model-D · Deep Sub", mc);
            clip.color = 3;
            finalizeClip(clip);
            put(layer, 2, std::move(clip));
        }
    }

    // =========================================================================
    // L7 — Drum Player (drum grid + Synth Macro envelopes + stutter)
    // =========================================================================
    {
        Layer& layer = comp.layers[7];
        layer.name = "8 · Drum Player";
        layer.color = 3;
        layer.group = 1;
        layer.audio_output = 2; // Rhythm Bus
        layer.volume = 0.55f;
        layer.transition_secs = 0.2f;
        setInstrument(layer, "drum_player", 0.62f);
        layer.audio_effects.push_back(layerFx(
            "transient_shaper", json{{"attack", 0.28f}, {"sustain", 0.15f}, {"speed", 1.0f}}));
        layer.audio_effects.push_back(layerFx(
            "stutter", json{{"interval", "16n"}, {"auto_stutter", true}, {"chance", 0.12f},
                            {"speed_start", 1.0f}, {"speed_end", 1.0f}, {"wet", 0.85f}}));

        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 4;
            mc.view_mode = 1;
            for (int step = 0; step < 16; ++step) {
                const double t = step * 0.25;
                if (step % 4 == 0) mc.notes.push_back(note(36, t, 0.2, 0.95f));
                if (step % 4 == 2) mc.notes.push_back(note(42, t, 0.12, 0.7f));
                else mc.notes.push_back(note(42, t, 0.08, step % 2 == 0 ? 0.55f : 0.42f));
                if (step == 4 || step == 12) mc.notes.push_back(note(38, t, 0.2, 0.9f));
                if (step == 10) mc.notes.push_back(note(38, t, 0.12, 0.55f));
                if (step == 12) mc.notes.push_back(note(46, t + 0.12, 0.22, 0.75f));
                if (step % 4 == 1 && step > 4) mc.notes.push_back(note(39, t, 0.12, 0.45f));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("vol", {{0.0, 0.85f}, {2.0, 1.0f}, {4.0, 0.85f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("start", {{0.0, 0.05f}, {2.0, 0.0f}, {4.0, 0.05f}}));
            Clip clip = midiClip("Drum Player · 16-Step Groove", mc, 1);
            clip.color = 1;
            clip.effects.push_back(fx("bright_contrast", "punchy"));
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 8;
            mc.view_mode = 1;
            for (int step = 0; step < 64; ++step) {
                const double t = step * 0.125;
                if (step % 8 == 0) mc.notes.push_back(note(36, t, 0.2, 0.95f));
                if (step % 8 == 4) mc.notes.push_back(note(38, t, 0.2, 0.88f));
                if (step % 2 == 0)
                    mc.notes.push_back(note(42, t, 0.08, 0.5f + 0.15f * (step % 4 == 0)));
                if (step % 16 == 13) mc.notes.push_back(note(43, t, 0.2, 0.7f));
                if (step % 16 == 15) mc.notes.push_back(note(45, t, 0.2, 0.65f));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("speed", {{0.0, 1.0f}, {4.0, 1.08f}, {8.0, 1.0f}}));
            Clip clip = midiClip("Drum Player · Breakbeat", mc, 1);
            clip.color = 2;
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 8;
            mc.view_mode = 1;
            for (int step = 0; step < 16; ++step) {
                const double t = step * 0.25;
                if (step >= 12) mc.notes.push_back(note(45 + (step % 3) * 2, t, 0.2f, 0.85f));
                if (step < 4) mc.notes.push_back(note(36, t, 0.2f, 0.8f));
                if (step % 2 == 1) mc.notes.push_back(note(42, t, 0.1f, 0.55f));
            }
            Clip clip = midiClip("Drum Player · Fill", mc, 1);
            clip.color = 3;
            finalizeClip(clip);
            put(layer, 2, std::move(clip));
        }
    }

    // =========================================================================
    // L8 — Wavetable
    // =========================================================================
    {
        Layer& layer = comp.layers[8];
        layer.name = "9 · Wavetable";
        layer.color = 4;
        layer.group = 1;
        layer.audio_output = 1; // Music Bus
        layer.volume = 0.48f;
        layer.pan = 0.12f;
        layer.transition_secs = 0.2f;
        setInstrument(layer, "wavetable", 0.58f);
        layer.audio_effects.push_back(layerFx(
            "reverb", json{{"room_size", 0.85f}, {"damp", 35.0f}, {"width", 100.0f},
                           {"wet", 0.34f}, {"dry", 0.88f}}));
        layer.audio_effects.push_back(layerFx(
            "stutter", json{{"interval", "8n"}, {"auto_stutter", false}, {"engage", false},
                            {"wet", 0.9f}}));

        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int roots[] = {48, 44, 51, 46};
            for (int bar = 0; bar < 4; ++bar) {
                const double start = bar * 2.0;
                mc.notes.push_back(note(roots[bar], start, 1.9, 0.78f));
                mc.notes.push_back(note(roots[bar] + 7, start, 1.9, 0.66f));
                mc.notes.push_back(note(roots[bar] + 12, start, 1.9, 0.6f));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("wave_pos", {{0.0, 0.15f}, {2.0, 0.6f}, {4.0, 0.9f}, {6.0, 0.5f},
                                      {8.0, 0.15f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("cutoff", {{0.0, 0.25f}, {4.0, 0.7f}, {8.0, 0.3f}}));
            Clip clip = midiClip("Wavetable · Chord Progression", mc);
            clip.color = 1;
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 8;
            for (int i = 0; i < 32; ++i) {
                const int pitch = 60 + ((i * 3) % 12) + ((i / 8) % 2) * 12;
                mc.notes.push_back(note(pitch, i * 0.25, 0.18f, 0.7f));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("wave_pos", {{0.0, 0.1f}, {1.0, 0.9f}, {2.0, 0.2f}, {3.0, 0.95f},
                                      {4.0, 0.1f}, {6.0, 0.9f}, {8.0, 0.15f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("warp", {{0.0, -0.6f}, {4.0, 0.6f}, {8.0, -0.6f}}));
            Clip clip = midiClip("Wavetable · Morphing Arp", mc);
            clip.color = 2;
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
    }

    // =========================================================================
    // L9 — Metallic Resonator (Granulator + Multitap Delay)
    // =========================================================================
    {
        Layer& layer = comp.layers[9];
        layer.name = "10 · Metallic Bells";
        layer.color = 5;
        layer.group = 1;
        layer.audio_output = 2; // Rhythm Bus
        layer.volume = 0.42f;
        layer.transition_secs = 0.2f;
        setInstrument(layer, "metallic", 0.55f);
        layer.audio_effects.push_back(layerFx(
            "granulator", json{{"grain_length", 70.0f}, {"overlap", 6.0f}, {"speed", 1.0f},
                               {"width", 0.9f}, {"wet", 0.35f}}));
        layer.audio_effects.push_back(layerFx(
            "multitap_delay", json{{"sync_mode", "bpm_sync"}, {"interval", "8nt"},
                                   {"taps", 4.0f}, {"feedback", 0.5f}, {"wet", 0.3f},
                                   {"dry", 0.9f}}));

        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int bells[] = {72, 76, 79, 84, 79, 76, 74, 79};
            for (int i = 0; i < 24; ++i) {
                const int idx = i % 8;
                mc.notes.push_back(note(bells[idx], i * 0.25 + (i % 4 == 2 ? 0.125 : 0.0),
                                        0.5f, 0.72f + 0.15f * (i % 3 == 0)));
            }
            mc.synth_macro_envelopes.push_back(
                macroEnv("decay", {{0.0, 0.3f}, {4.0, 0.8f}, {8.0, 0.35f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("inharmonicity", {{0.0, 0.2f}, {3.0, 0.9f}, {6.0, 0.35f},
                                           {8.0, 0.2f}}));
            Clip clip = midiClip("Metallic · Bell Arpeggio", mc);
            clip.color = 1;
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 4;
            const int tones[] = {60, 67, 72, 75, 72, 67, 64, 67};
            for (int i = 0; i < 16; ++i)
                mc.notes.push_back(note(tones[i % 8], i * 0.25, 0.4f, 0.68f));
            mc.synth_macro_envelopes.push_back(
                macroEnv("strike_hardness", {{0.0, 0.4f}, {2.0, 0.9f}, {4.0, 0.45f}}));
            Clip clip = midiClip("Metallic · Gamelan Grid", mc);
            clip.color = 2;
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
    }

    // =========================================================================
    // L10 — Karplus Strong
    // =========================================================================
    {
        Layer& layer = comp.layers[10];
        layer.name = "11 · Karplus Strong";
        layer.color = 6;
        layer.group = 1;
        layer.audio_output = 1; // Music Bus
        layer.volume = 0.48f;
        layer.pan = -0.08f;
        layer.transition_secs = 0.2f;
        setInstrument(layer, "karplus_strong", 0.58f);
        layer.audio_effects.push_back(layerFx(
            "multitap_delay", json{{"sync_mode", "bpm_sync"}, {"interval", "16n"},
                                   {"taps", 2.0f}, {"feedback", 0.38f}, {"wet", 0.24f},
                                   {"dry", 0.9f}}));
        layer.audio_effects.push_back(layerFx(
            "pumper", json{{"interval", "8n"}, {"amount", 0.25f}, {"length", 0.3f},
                           {"attack", 0.03f}, {"curve", -0.3f}}));

        {
            MidiClipData mc;
            mc.length_beats = 8.0f;
            mc.grid_division = 4;
            const int plucks[] = {64, 67, 71, 74, 76, 74, 71, 67};
            for (int i = 0; i < 32; ++i)
                mc.notes.push_back(note(plucks[i % 8], i * 0.25, 0.28f,
                                        i % 4 == 0 ? 0.9f : 0.7f));
            mc.synth_macro_envelopes.push_back(
                macroEnv("feedback", {{0.0, 0.35f}, {4.0, 0.8f}, {8.0, 0.4f}}));
            mc.synth_macro_envelopes.push_back(
                macroEnv("filter", {{0.0, 0.25f}, {3.0, 0.85f}, {6.0, 0.35f}, {8.0, 0.25f}}));
            Clip clip = midiClip("Karplus · Pluck Arpeggio", mc);
            clip.color = 1;
            finalizeClip(clip);
            put(layer, 0, std::move(clip));
        }
        {
            MidiClipData mc;
            mc.length_beats = 4.0f;
            mc.grid_division = 8;
            const int bassPlucks[] = {40, 40, 47, 45, 43, 43, 40, 38};
            for (int i = 0; i < 16; ++i)
                mc.notes.push_back(note(bassPlucks[i % 8], i * 0.25, 0.2f, 0.82f));
            mc.synth_macro_envelopes.push_back(
                macroEnv("pitch_tone", {{0.0, 0.2f}, {2.0, 0.8f}, {4.0, 0.25f}}));
            Clip clip = midiClip("Karplus · Bass Plucks", mc);
            clip.color = 2;
            finalizeClip(clip);
            put(layer, 1, std::move(clip));
        }
    }

    // =========================================================================
    // Dashboard panel (global macros + matrix triggers + piano monitor)
    // =========================================================================
    {
        DashboardConfig cfg;
        cfg.layouts.clear();
        DashboardLayout layout;
        layout.id = 1;
        layout.name = "Performance";
        layout.width = 1600;
        layout.height = 900;
        layout.background = "#0B0F12";
        layout.grid = 16;
        layout.snap = true;

        layout.controls.push_back(textControl(1, "RONA DEMO V020 · ALL MODULES", 40, 24, 1000,
                                              44, 30, true, "#80FFD2"));
        layout.controls.push_back(textControl(
            2, "DASHBOARD · 8 MACROS · MATRIX · PIANO MONITOR", 40, 72, 900, 28, 15, false,
            "#8EA3A0"));

        layout.controls.push_back(rotaryControl(
            3, "VIS OPACITY", "#80FFD2", 48, 120, 160, 170, 1.0f,
            {DashboardGroupBinding{"layer.0.opacity", 0.15f, 1.0f, "linear"},
             DashboardGroupBinding{"layer.1.opacity", 0.25f, 1.0f, "linear"}}));
        layout.controls.push_back(rotaryControl(
            4, "VIS MASTER", "#6EC6FF", 228, 120, 160, 170, 1.0f,
            {DashboardGroupBinding{"layer.2.opacity", 0.35f, 1.0f, "ease_in_out"},
             DashboardGroupBinding{"layer.3.opacity", 0.35f, 1.0f, "ease_in_out"}}));
        layout.controls.push_back(rotaryControl(
            5, "SYNTH OPACITY", "#B18CFF", 408, 120, 160, 170, 1.0f,
            {DashboardGroupBinding{"layer.5.opacity", 0.2f, 1.0f, "linear"},
             DashboardGroupBinding{"layer.8.opacity", 0.2f, 1.0f, "linear"}}));
        layout.controls.push_back(rotaryControl(
            6, "MASTER", "#FFD166", 588, 120, 160, 170, 0.92f,
            {DashboardGroupBinding{"comp.master", 0.4f, 1.0f, "ease_out"}}));

        std::vector<DashboardMatrixCell> cells;
        for (int i = 0; i < 8; ++i) {
            DashboardMatrixCell cell;
            cell.label = "SRC " + std::to_string(i + 1);
            DashboardMatrixTarget target;
            target.layer = 0;
            target.column = i;
            if (comp.layers[0].clips[static_cast<size_t>(i)])
                target.clip_id = comp.layers[0].clips[static_cast<size_t>(i)]->id;
            cell.actions.push_back(target);
            cells.push_back(cell);
        }
        layout.controls.push_back(matrixControl(7, "SOURCE MATRIX · LAYER 1", 800, 120, 720,
                                                360, 2, 4, cells));

        DashboardControl piano;
        piano.id = 8;
        piano.type = DashboardControlType::Piano;
        piano.label = "MIDI MONITOR";
        piano.color = "#FF4FA3";
        piano.x = 48;
        piano.y = 340;
        piano.width = 680;
        piano.height = 190;
        piano.piano.start_note = 36;
        piano.piano.octaves = 4;
        piano.piano.channel = -1;
        layout.controls.push_back(piano);

        std::vector<DashboardMatrixCell> audioCells;
        for (int i = 0; i < 8; ++i) {
            DashboardMatrixCell cell;
            cell.label = "AUDIO " + std::to_string(i + 1);
            const int layerIdx = 5 + (i % 6);
            DashboardMatrixTarget target;
            target.layer = layerIdx;
            target.column = 0;
            if (comp.layers[static_cast<size_t>(layerIdx)].clips[0])
                target.clip_id = comp.layers[static_cast<size_t>(layerIdx)].clips[0]->id;
            cell.actions.push_back(target);
            audioCells.push_back(cell);
        }
        layout.controls.push_back(matrixControl(9, "AUDIO LAUNCH MATRIX", 48, 580, 680, 240,
                                                2, 4, audioCells));

        layout.controls.push_back(textControl(
            10,
            "Tips: klik cell grid untuk memicu clip. Layer 1-5 berisi semua source, VFX, 3D, "
            "media, web, container, dan template AV. Layer 6-11 adalah 6 layer instrumen "
            "dengan MIDI Clip + Synth Macro envelopes.",
            800, 520, 720, 120, 17, false, "#C7D2D0"));

        cfg.layouts.push_back(layout);
        cfg.active_layout = 1;
        cfg.next_layout_id = 2;
        cfg.next_control_id = 11;
        comp.dashboard_panel = cfg;
    }

    // Refresh deck snapshot (Deck 1 mirrors the current layer grid, like the app save).
    {
        Deck deck;
        deck.name = "Deck 1";
        deck.columns = comp.columns;
        deck.clips.resize(comp.layers.size());
        for (size_t l = 0; l < comp.layers.size(); ++l) deck.clips[l] = comp.layers[l].clips;
        comp.decks.push_back(std::move(deck));
        comp.current_deck = 0;
    }
    comp.next_id = gNextId;

    // Validate every node graph in the composed project before writing.
    int graphCount = 0;
    bool invalid = false;
    for (const Layer& layer : comp.layers) {
        for (const auto& slot : layer.clips) {
            if (!slot) continue;
            auto check = [&](const NodeGraph& graph, const char* where) {
                CompiledGraph compiled;
                std::string error;
                if (!compileNodeGraph(graph, compiled, &error)) {
                    std::fprintf(stderr, "invalid graph (%s): %s\n", where, error.c_str());
                    invalid = true;
                }
                ++graphCount;
            };
            const json& src = slot->source;
            const std::string id = src.value("id", std::string());
            if (id == "rona_nodes" && src.contains("settings") &&
                src["settings"].is_object() && src["settings"].contains("graph")) {
                check(NodeGraph::fromJson(src["settings"]["graph"]), slot->name.c_str());
            }
            if (slot->clip_graph)
                check(slot->clip_graph->graph, slot->name.c_str());
        }
    }
    if (invalid) return 3;

    const fs::path out(outPath);
    if (out.has_parent_path()) fs::create_directories(out.parent_path());
    std::error_code ec;
    fs::remove(out, ec);
    const ProjectResult saved = saveProject(out.string(), comp);
    if (!saved.ok) {
        std::fprintf(stderr, "save failed: %s\n", saved.error.c_str());
        return 4;
    }
    std::printf("Wrote %s (%llu bytes, %d layers, %d columns, %d graphs validated)\n",
                out.string().c_str(),
                static_cast<unsigned long long>(fs::file_size(out, ec)), 11, kColumns,
                graphCount);

    // Reload to prove the saved archive opens cleanly.
    Composition loaded;
    ThumbnailMap thumbs;
    const ProjectResult opened = loadProject(out.string(), loaded, &thumbs);
    if (!opened.ok) {
        std::fprintf(stderr, "reload failed: %s\n", opened.error.c_str());
        return 5;
    }
    std::printf("Reloaded OK: %zu layers, %zu columns\n", loaded.layers.size(),
                loaded.columns.size());
    return 0;
}
