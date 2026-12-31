#include "rona/domain/platform_sources.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "extensions/source/source_catalog.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <system_error>
#include <unordered_set>

namespace rona::core {
namespace {

using nlohmann::json;

json color(const char* value) {
    return json{{"color", value}};
}

SourceFamilyPreset preset(const char* id, const char* name, json params) {
    return SourceFamilyPreset{id, name, std::move(params)};
}

std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string slug(const std::string& name) {
    std::string out;
    bool dash = false;
    for (char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) {
            out += static_cast<char>(std::tolower(u));
            dash = false;
        } else if (!out.empty() && !dash) {
            out += '-';
            dash = true;
        }
        if (out.size() >= 40) break;
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "preset" : out;
}

std::string newKey() {
    static std::mt19937_64 rng{std::random_device{}()};
    static const char* digits = "0123456789abcdef";
    std::string key;
    for (int i = 0; i < 16; ++i) key += digits[rng() & 0xF];
    return key;
}

json settingsOf(const Clip& clip) {
    if (!clip.source.contains("settings") || !clip.source["settings"].is_object())
        return json::object();
    return clip.source["settings"];
}

void copyIfPresent(const json& from, json& to, const char* key) {
    const auto it = from.find(key);
    if (it != from.end()) to[key] = *it;
}

/// Reads one preset file. Returns false when the file is not a Rona source preset.
bool readPresetFile(const std::filesystem::path& path, UserSourcePreset& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const json parsed = json::parse(buffer.str(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return false;
    if (parsed.value("format", std::string()) != "rona-source-preset") return false;
    if (parsed.value("formatVersion", 0) != 1) return false;
    if (!parsed.contains("source") || !parsed["source"].is_object()) return false;

    out.key = parsed.value("key", std::string());
    if (out.key.empty()) out.key = path.stem().string();
    out.name = parsed.value("name", std::string());
    if (out.name.empty()) out.name = "Preset";
    out.engine = parsed.value("engine", std::string());
    out.source = parsed["source"];
    return true;
}

std::filesystem::path presetPath(const std::string& directory, const UserSourcePreset& preset) {
    const std::string shortKey = preset.key.size() > 8 ? preset.key.substr(0, 8) : preset.key;
    return std::filesystem::path(directory) / (slug(preset.name) + "-" + shortKey + ".json");
}

} // namespace

const std::vector<SourceFamily>& sourceFamilies() {
    static const std::vector<SourceFamily> families = [] {
        std::vector<SourceFamily> out;

        SourceFamily colorField;
        colorField.id = "color_field";
        colorField.name = "Solid / Gradient / Checker";
        colorField.section = "video";
        colorField.engine = "nodes";
        colorField.generator = "color_field";
        colorField.defaults = json{{"mode", "solid"},
                                   {"color", "#0E1012"},
                                   {"color_a", "#101314"},
                                   {"color_b", "#80FFD2"},
                                   {"angle", 0.0f},
                                   {"cells", 8.0f},
                                   {"offset", 0.0f},
                                   {"speed", 0.0f}};
        colorField.presets = {
            preset("solid-mint", "Solid Mint", json{{"mode", "solid"}, {"color", "#80FFD2"}}),
            preset("solid-white", "Solid White", json{{"mode", "solid"}, {"color", "#FFFFFF"}}),
            preset("solid-pink", "Solid Neon Pink",
                   json{{"mode", "solid"}, {"color", "#FF4FA3"}}),
            preset("gradient-mint", "Gradient Mint Fade",
                   json{{"mode", "gradient"},
                        {"angle", 0.0f},
                        {"color_a", "#101314"},
                        {"color_b", "#80FFD2"}}),
            preset("gradient-sunset", "Gradient Sunset",
                   json{{"mode", "gradient"},
                        {"angle", 120.0f},
                        {"color_a", "#FF6B35"},
                        {"color_b", "#7A1FA2"}}),
            preset("gradient-ice", "Gradient Ice",
                   json{{"mode", "gradient"},
                        {"angle", 45.0f},
                        {"color_a", "#0A1A2F"},
                        {"color_b", "#6EC6FF"}}),
            preset("checker-fine", "Checker Fine",
                   json{{"mode", "checker"},
                        {"color_a", "#0E1012"},
                        {"color_b", "#3E5A55"},
                        {"cells", 24.0f}}),
            preset("checker-bold", "Checker Bold",
                   json{{"mode", "checker"},
                        {"color_a", "#0E1012"},
                        {"color_b", "#80FFD2"},
                        {"cells", 4.0f}}),
            preset("checker-scroll", "Checker Scroll",
                   json{{"mode", "checker"},
                        {"color_a", "#0E1012"},
                        {"color_b", "#6EC6FF"},
                        {"cells", 10.0f},
                        {"speed", 0.25f}}),
        };
        out.push_back(colorField);

        SourceFamily lines;
        lines.id = "lines";
        lines.name = "Lines";
        lines.section = "video";
        lines.engine = "nodes";
        lines.generator = "pattern";
        lines.defaults = json{{"mode", "lines"},
                              {"color", "#80FFD2"},
                              {"count", 18.0f},
                              {"thickness", 0.012f},
                              {"angle", 45.0f},
                              {"speed", 0.05f},
                              {"spacing", 0.06f},
                              {"backdrop_opacity", 0.0f},
                              {"background", "#000000"}};
        lines.presets = {
            preset("pan-45", "45 Degree Pan", json{{"angle", 45.0f}}),
            preset("neon-up", "Neon Up",
                   json{{"angle", 90.0f},
                        {"color", "#FF4FA3"},
                        {"count", 26.0f},
                        {"thickness", 0.018f}}),
            preset("dense", "Dense",
                   json{{"count", 44.0f}, {"spacing", 0.03f}, {"thickness", 0.006f}}),
        };
        out.push_back(lines);

        SourceFamily rings;
        rings.id = "rings";
        rings.name = "Rings";
        rings.section = "video";
        rings.engine = "nodes";
        rings.generator = "pattern";
        rings.defaults = json{{"mode", "rings"},
                              {"color", "#6EC6FF"},
                              {"count", 18.0f},
                              {"thickness", 0.01f},
                              {"angle", 0.0f},
                              {"speed", 0.05f},
                              {"spacing", 0.05f},
                              {"backdrop_opacity", 0.0f},
                              {"background", "#000000"}};
        rings.presets = {
            preset("neon", "Neon Rings", json{{"color", "#80FFD2"}}),
            preset("radar", "Radar",
                   json{{"count", 12.0f}, {"speed", 0.18f}, {"thickness", 0.007f}}),
            preset("bold", "Bold",
                   json{{"count", 8.0f}, {"thickness", 0.03f}, {"spacing", 0.1f}}),
        };
        out.push_back(rings);

        SourceFamily spiral;
        spiral.id = "spiral";
        spiral.name = "Spiral";
        spiral.section = "video";
        spiral.engine = "nodes";
        spiral.generator = "pattern";
        spiral.defaults = json{{"mode", "spiral"},
                               {"color", "#FF9F5A"},
                               {"count", 24.0f},
                               {"thickness", 0.012f},
                               {"angle", 0.0f},
                               {"speed", 0.08f},
                               {"spacing", 0.05f},
                               {"backdrop_opacity", 0.0f},
                               {"background", "#000000"}};
        spiral.presets = {
            preset("arm", "Arm", json{{"count", 36.0f}}),
            preset("tight", "Tight", json{{"count", 60.0f}, {"spacing", 0.03f}}),
            preset("slow", "Slow", json{{"speed", 0.02f}, {"color", "#80FFD2"}}),
        };
        out.push_back(spiral);

        SourceFamily testcard;
        testcard.id = "testcard";
        testcard.name = "Test Card";
        testcard.section = "video";
        testcard.engine = "nodes";
        testcard.generator = "testcard";
        testcard.defaults = json{{"line", "#80FFD2"},
                                 {"background", "#0A0B0C"},
                                 {"bars", true},
                                 {"grid", true},
                                 {"circles", true}};
        testcard.presets = {
            preset("full", "Full", json::object()),
            preset("grid", "Grid Only", json{{"bars", false}, {"circles", false}}),
            preset("bars", "Bars", json{{"grid", false}, {"circles", false}}),
        };
        out.push_back(testcard);

        SourceFamily strobe;
        strobe.id = "strobe";
        strobe.name = "Strobe";
        strobe.section = "video";
        strobe.engine = "nodes";
        strobe.generator = "strobe";
        strobe.defaults = json{{"color", "#FFFFFF"},
                               {"background", "#000000"},
                               {"division", 1.0f},
                               {"duty", 0.25f},
                               {"fade", 0.15f},
                               {"invert", false}};
        strobe.presets = {
            preset("quarter", "Quarter Note", json{{"division", 4.0f}, {"duty", 0.12f}}),
            preset("half", "Half Beat", json{{"division", 2.0f}, {"duty", 0.4f}}),
            preset("invert", "Invert", json{{"invert", true}, {"color", "#80FFD2"}}),
        };
        out.push_back(strobe);

        SourceFamily noise;
        noise.id = "noise";
        noise.name = "Static";
        noise.section = "video";
        noise.engine = "nodes";
        noise.generator = "noise";
        noise.defaults = json{{"scale", 1.0f}, {"speed", 0.2f}, {"tint", "#FFFFFF"}};
        noise.presets = {
            preset("fine", "Fine", json{{"scale", 2.0f}, {"speed", 0.35f}}),
            preset("coarse", "Coarse", json{{"scale", 0.5f}, {"speed", 0.1f}}),
            preset("warm", "Warm", json{{"tint", "#FFB86B"}}),
        };
        out.push_back(noise);

        SourceFamily text;
        text.id = "text";
        text.name = "Text";
        text.section = "video";
        text.engine = "nodes";
        text.generator = "text";
        text.defaults = json{{"text", "RONA"},
                             {"font", rona::platform_sources::kDefaultUiFont},
                             {"size", 140.0f},
                             {"weight", 700.0f},
                             {"tracking", 0.0f},
                             {"leading", 1.05f},
                             {"align", "center"},
                             {"fill", "#FFFFFF"},
                             {"motion", "none"},
                             {"speed", 0.6f},
                             {"stagger", 0.35f},
                             {"amount", 40.0f},
                             {"bpm_sync", false}};
        text.presets = {
            preset("kinetic", "Kinetic",
                   json{{"motion", "wave"}, {"bpm_sync", true}, {"speed", 0.8f}}),
            preset("typewriter", "Typewriter",
                   json{{"motion", "typewriter"}, {"speed", 0.5f}}),
            preset("marquee", "Marquee",
                   json{{"motion", "marquee"},
                        {"text", "RONA  \\u00b7  SYNTETIKA  \\u00b7"},
                        {"size", 96.0f},
                        {"fill", "#80FFD2"}}),
        };
        out.push_back(text);

        SourceFamily drumVisual;
        drumVisual.id = "drum_visual";
        drumVisual.name = "Drum Visual";
        drumVisual.section = "av_drum";
        drumVisual.engine = "nodes";
        drumVisual.generator = "pattern";
        drumVisual.defaults = json{{"mode", "rings"},
                                   {"color", "#80FFD2"},
                                   {"count", 10.0f},
                                   {"thickness", 0.010f},
                                   {"angle", 0.0f},
                                   {"speed", 0.10f},
                                   {"spacing", 0.042f},
                                   {"backdrop_opacity", 0.0f},
                                   {"background", "#08090C"}};
        drumVisual.presets = {
            preset("neon-beat", "Neon Drum Beat",
                   json{{"mode", "rings"}, {"color", "#80FFD2"}, {"count", 10.0f}}),
            preset("cyber-grid", "Cyber Grid Beat",
                   json{{"mode", "lines"}, {"color", "#FF2E93"}, {"count", 16.0f}, {"angle", 45.0f}}),
            preset("gamelan-pulse", "Gamelan Pulse",
                   json{{"mode", "spiral"}, {"color", "#FF9F1C"}, {"count", 20.0f}, {"speed", 0.14f}}),
            preset("industrial-slam", "Industrial Slam",
                   json{{"mode", "rings"}, {"color", "#E8E8EC"}, {"count", 8.0f}, {"thickness", 0.014f}}),
        };
        out.push_back(drumVisual);

        SourceFamily param3d;
        param3d.id = "parametric_3d";
        param3d.name = "Parametric 3D";
        param3d.section = "video";
        param3d.engine = "nodes";
        param3d.generator = "parametric_3d";
        param3d.defaults = json{{"shape", "torus_knot"},
                                {"p_wind", 3.0f},
                                {"q_wind", 5.0f},
                                {"morph", 0.45f},
                                {"rot_x", 35.0f},
                                {"rot_y", 25.0f},
                                {"speed", 0.8f},
                                {"scale", 100.0f},
                                {"line_width", 1.8f},
                                {"color", "#80FFD2"},
                                {"secondary_color", "#B18CFF"},
                                {"backdrop_opacity", 0.0f},
                                {"background", "#08090C"}};
        param3d.presets = {
            preset("torus-knot", "Torus Knot 3:5",
                   json{{"shape", "torus_knot"}, {"p_wind", 3.0f}, {"q_wind", 5.0f}}),
            preset("gerstner-ocean", "Gerstner Ocean",
                   json{{"shape", "gerstner_ocean"}, {"color", "#6EC6FF"}, {"morph", 0.65f}}),
            preset("mobius-neon", "Mobius Ribbon",
                   json{{"shape", "mobius_strip"}, {"color", "#FF2E93"}, {"secondary_color", "#80FFD2"}}),
            preset("supershape-orb", "Supershape 3D",
                   json{{"shape", "supershape_3d"}, {"p_wind", 4.0f}, {"color", "#FF9F0A"}}),
        };
        out.push_back(param3d);

        // Particle Life is a standalone visual source: self-contained stateful simulation
        // and renderer in one node, independent from the hidden point-cloud pipeline.
        SourceFamily particleLife;
        particleLife.id = "particle_life";
        particleLife.name = "Particle Life";
        particleLife.section = "video";
        particleLife.engine = "nodes";
        particleLife.generator = "particle_life";
        particleLife.defaults = json{{"count", 800.0f},
                                     {"types", 5.0f},
                                     {"speed", 1.0f},
                                     {"damping", 0.88f},
                                     {"repulsion", 0.03f},
                                     {"interaction", 0.15f},
                                     {"density_limit", 6.0f},
                                     {"force_scale", 2.0f},
                                     {"seed", 7.0f},
                                     {"size", 3.0f},
                                     {"opacity", 1.0f},
                                     {"glow", 0.55f},
                                     {"additive", true},
                                     {"background_opacity", 0.0f},
                                     {"background", "#05070B"}};
        particleLife.presets = {
            preset("classic", "Particle Life Classic",
                   json{{"count", 800.0f}, {"types", 5.0f}, {"seed", 7.0f},
                        {"interaction", 0.15f}, {"repulsion", 0.03f},
                        {"damping", 0.88f}, {"density_limit", 6.0f},
                        {"force_scale", 2.0f}, {"glow", 0.55f}}),
            preset("cells", "Particle Life Cells",
                   json{{"count", 900.0f}, {"types", 6.0f}, {"seed", 21.0f},
                        {"interaction", 0.12f}, {"repulsion", 0.028f},
                        {"damping", 0.88f}, {"density_limit", 5.0f},
                        {"force_scale", 2.2f}, {"speed", 0.9f}, {"glow", 0.45f}}),
            preset("swarm", "Particle Life Swarm",
                   json{{"count", 700.0f}, {"types", 2.0f}, {"seed", 13.0f},
                        {"interaction", 0.17f}, {"repulsion", 0.035f},
                        {"damping", 0.9f}, {"density_limit", 6.0f},
                        {"force_scale", 1.6f}, {"glow", 0.6f}}),
            preset("nebula", "Particle Life Nebula",
                   json{{"count", 1200.0f}, {"types", 5.0f}, {"seed", 34.0f},
                        {"interaction", 0.14f}, {"repulsion", 0.03f},
                        {"damping", 0.88f}, {"density_limit", 6.0f},
                        {"force_scale", 1.8f}, {"size", 2.6f}, {"glow", 0.9f},
                        {"additive", true}, {"background_opacity", 1.0f},
                        {"background", "#03050A"}}),
        };
        out.push_back(particleLife);

        // Particle 3D / particle pipeline source templates are temporarily hidden from the
        // catalog together with their heavy visual nodes; they return once that renderer is
        // rebuilt. Legacy projects still load their saved node graphs.

        SourceFamily voronoiFam;
        voronoiFam.id = "voronoi_plexus";
        voronoiFam.name = "Voronoi & Plexus";
        voronoiFam.section = "video";
        voronoiFam.engine = "nodes";
        voronoiFam.generator = "voronoi";
        voronoiFam.defaults = json{{"mode", "plexus_voronoi"},
                                   {"color", "#80FFD2"},
                                   {"accent", "#FF9F0A"},
                                   {"points", 24.0f},
                                   {"reach", 0.28f},
                                   {"pulse", 0.25f},
                                   {"speed", 0.65f},
                                   {"line_width", 1.6f},
                                   {"backdrop_opacity", 0.0f},
                                   {"background", "#08090C"}};
        voronoiFam.presets = {
            preset("cyber-plexus", "Cyber Plexus",
                   json{{"mode", "plexus_only"}, {"points", 32.0f}, {"color", "#80FFD2"}}),
            preset("voronoi-amber", "Amber Voronoi",
                   json{{"mode", "voronoi_cells"}, {"color", "#FF9F0A"}, {"accent", "#FFFFFF"}}),
            preset("constellation", "Constellation",
                   json{{"mode", "plexus_voronoi"}, {"points", 20.0f}, {"color", "#B18CFF"}}),
        };
        out.push_back(voronoiFam);

        SourceFamily metaballsFam;
        metaballsFam.id = "metaballs";
        metaballsFam.name = "Liquid Metaballs";
        metaballsFam.section = "video";
        metaballsFam.engine = "nodes";
        metaballsFam.generator = "metaballs";
        metaballsFam.defaults = json{{"style", "classic"},
                                     {"blobs", 7.0f},
                                     {"radius", 0.45f},
                                     {"threshold", 0.52f},
                                     {"spread", 0.55f},
                                     {"pulse", 0.30f},
                                     {"speed", 0.85f},
                                     {"outline_only", false},
                                     {"color_a", "#80FFD2"},
                                     {"color_b", "#B18CFF"},
                                     {"accent", "#FFE600"},
                                     {"splat_color", "#FF2E93"},
                                     {"backdrop_opacity", 0.0f}};
        metaballsFam.presets = {
            preset("mint-plasma", "Mint Plasma",
                   json{{"color_a", "#80FFD2"}, {"color_b", "#3A7F6E"}}),
            preset("contour-topo", "Topographic Contours",
                   json{{"outline_only", true}, {"blobs", 9.0f}, {"color_a", "#FF9F0A"}}),
            preset("violet-mercury", "Violet Mercury",
                   json{{"color_a", "#E6D8FF"}, {"color_b", "#7A1FA2"}, {"radius", 0.55f}}),
            preset("liquid-chrome", "Liquid Chrome",
                   json{{"style", "liquid_chrome"}, {"color_a", "#F4F4F4"},
                        {"color_b", "#0A0A0C"}, {"accent", "#FFE600"}, {"radius", 0.52f}}),
            preset("ink-splatter", "Ink Splatter",
                   json{{"style", "ink_splatter"}, {"color_a", "#FF2E93"},
                        {"color_b", "#0A0A0C"}, {"accent", "#FFE600"}, {"blobs", 6.0f}}),
        };
        out.push_back(metaballsFam);

        SourceFamily rdFam;
        rdFam.id = "reaction_diffusion";
        rdFam.name = "Reaction Diffusion";
        rdFam.section = "video";
        rdFam.engine = "nodes";
        rdFam.generator = "reaction_diffusion";
        rdFam.defaults = json{{"preset", "coral_maze"},
                              {"color_a", "#80FFD2"},
                              {"color_b", "#101318"},
                              {"feed", 0.055f},
                              {"kill", 0.062f},
                              {"scale", 2.2f},
                              {"speed", 1.0f},
                              {"sharpness", 0.65f},
                              {"backdrop_opacity", 0.0f}};
        rdFam.presets = {
            preset("coral-labyrinth", "Coral Labyrinth",
                   json{{"preset", "coral_maze"}, {"color_a", "#80FFD2"}}),
            preset("mitosis-cells", "Mitosis Cells",
                   json{{"preset", "mitosis_cells"}, {"color_a", "#FF4FA3"}, {"scale", 2.8f}}),
            preset("pulsing-solitons", "Pulsing Solitons",
                   json{{"preset", "pulsing_solitons"}, {"color_a", "#FF9F0A"}}),
        };
        out.push_back(rdFam);

        SourceFamily lsysFam;
        lsysFam.id = "lsystem_fractal";
        lsysFam.name = "L-System & Superformula";
        lsysFam.section = "video";
        lsysFam.engine = "nodes";
        lsysFam.generator = "lsystem";
        lsysFam.defaults = json{{"mode", "gielis_supershape"},
                                {"iterations", 4.0f},
                                {"angle", 28.0f},
                                {"growth", 0.85f},
                                {"symmetry", 6.0f},
                                {"speed", 0.65f},
                                {"line_width", 1.8f},
                                {"color", "#80FFD2"},
                                {"tip_color", "#FF9F0A"},
                                {"backdrop_opacity", 0.0f},
                                {"background", "#08090C"}};
        lsysFam.presets = {
            preset("sacred-superformula", "Sacred Superformula",
                   json{{"mode", "gielis_supershape"}, {"symmetry", 6.0f}, {"color", "#80FFD2"}}),
            preset("fractal-canopy", "Fractal Canopy",
                   json{{"mode", "fractal_tree"}, {"symmetry", 1.0f}, {"iterations", 5.0f}}),
            preset("electric-arc", "Electric Lightning",
                   json{{"mode", "lightning_arc"}, {"symmetry", 5.0f}, {"color", "#B18CFF"}}),
            preset("crystal-star", "Crystal Snowflake",
                   json{{"mode", "crystal_snowflake"}, {"symmetry", 6.0f}, {"color", "#6EC6FF"}}),
        };
        out.push_back(lsysFam);

        SourceFamily eucDrums;
        eucDrums.id = "euclidean_drums";
        eucDrums.name = "Euclidean Percussion";
        eucDrums.section = "av_drum";
        eucDrums.engine = "nodes";
        eucDrums.generator = "voronoi";
        eucDrums.defaults = json{{"mode", "plexus_voronoi"},
                                 {"color", "#80FFD2"},
                                 {"accent", "#FF9F0A"},
                                 {"points", 26.0f},
                                 {"reach", 0.30f},
                                 {"pulse", 0.38f},
                                 {"speed", 0.70f},
                                 {"line_width", 1.8f},
                                 {"backdrop_opacity", 0.0f},
                                 {"background", "#08090C"}};
        eucDrums.presets = {
            preset("polyrhythm-808", "Polyrhythm 808",
                   json{{"color", "#80FFD2"}, {"accent", "#FF9F0A"}, {"points", 26.0f}}),
            preset("tribal-euclid", "Tribal Euclidean",
                   json{{"color", "#FF9F0A"}, {"accent", "#FF2E93"}, {"points", 32.0f}}),
        };
        out.push_back(eucDrums);

        SourceFamily eucGamelan;
        eucGamelan.id = "euclidean_gamelan";
        eucGamelan.name = "Euclidean Gamelan";
        eucGamelan.section = "av_melody";
        eucGamelan.engine = "nodes";
        eucGamelan.generator = "voronoi";
        eucGamelan.defaults = json{{"mode", "plexus_voronoi"},
                                   {"color", "#FF9F0A"},
                                   {"accent", "#80FFD2"},
                                   {"points", 22.0f},
                                   {"reach", 0.30f},
                                   {"pulse", 0.35f},
                                   {"speed", 0.55f},
                                   {"line_width", 1.8f},
                                   {"backdrop_opacity", 0.0f},
                                   {"background", "#08090C"}};
        eucGamelan.presets = {
            preset("pelog-bronze", "Pelog Bronze Kaleido",
                   json{{"color", "#FF9F0A"}, {"accent", "#80FFD2"}, {"points", 22.0f}}),
            preset("tibetan-mandala", "Tibetan Mandala",
                   json{{"color", "#B18CFF"}, {"accent", "#FFE4B5"}, {"points", 18.0f}}),
        };
        out.push_back(eucGamelan);

        SourceFamily acidTunnel;
        acidTunnel.id = "acid_tunnel";
        acidTunnel.name = "Acid Model-D Tunnel";
        acidTunnel.section = "av_bassline";
        acidTunnel.engine = "nodes";
        acidTunnel.generator = "parametric_3d";
        acidTunnel.defaults = json{{"shape", "torus_knot"},
                                   {"p_wind", 3.0f},
                                   {"q_wind", 5.0f},
                                   {"morph", 0.50f},
                                   {"rot_x", 35.0f},
                                   {"rot_y", 25.0f},
                                   {"speed", 0.95f},
                                   {"scale", 85.0f},
                                   {"line_width", 2.0f},
                                   {"color", "#80FFD2"},
                                   {"secondary_color", "#FF2E93"},
                                   {"backdrop_opacity", 0.0f},
                                   {"background", "#08090C"}};
        acidTunnel.presets = {
            preset("berlin-303", "Berlin 303 Tunnel",
                   json{{"shape", "torus_knot"}, {"color", "#80FFD2"}, {"secondary_color", "#FF2E93"}}),
            preset("mobius-rave", "Mobius Acid Rave",
                   json{{"shape", "mobius_strip"}, {"color", "#FF9F0A"}, {"secondary_color", "#B18CFF"}}),
        };
        out.push_back(acidTunnel);

        SourceFamily wtBass;
        wtBass.id = "wavetable_bass";
        wtBass.name = "Wavetable Sub Bass";
        wtBass.section = "av_bassline";
        wtBass.engine = "nodes";
        wtBass.generator = "audio_displace";
        wtBass.defaults = json{{"mode", "radial_eq_bars"},
                               {"amount", 0.75f},
                               {"bands", 32.0f},
                               {"speed", 1.1f},
                               {"color_a", "#80FFD2"},
                               {"color_b", "#FF2E93"},
                               {"mix", 1.0f}};
        wtBass.presets = {
            preset("cyber-reese", "Cyber Reese EQ",
                   json{{"mode", "radial_eq_bars"}, {"color_a", "#80FFD2"}, {"color_b", "#FF2E93"}}),
            preset("fm-waterfall", "FM Grit Waterfall",
                   json{{"mode", "waterfall_spectrum"}, {"color_a", "#FF9F0A"}, {"color_b", "#B18CFF"}}),
        };
        out.push_back(wtBass);

        SourceFamily basslineGen;
        basslineGen.id = "bassline_generator";
        basslineGen.name = "Bassline Generator";
        basslineGen.section = "av_bassline";
        basslineGen.engine = "nodes";
        basslineGen.generator = "bassline_generator";
        basslineGen.defaults = json{{"genre", "tech_house"},
                                    {"kick_hz", 0.0f},
                                    {"root_note", 0.0f},
                                    {"scale", "minor"},
                                    {"bars", 1.0f},
                                    {"density", 0.5f},
                                    {"variation", 0.25f},
                                    {"octave_jump", 0.45f},
                                    {"swing", 0.0f},
                                    {"gate", 1.0f},
                                    {"sidechain", 0.55f},
                                    {"tone", 0.5f},
                                    {"drive", 0.35f},
                                    {"resonance", 0.35f},
                                    {"sub_level", 0.5f},
                                    {"mid_level", 0.5f},
                                    {"decay", 0.30f},
                                    {"release", 0.18f},
                                    {"gain", 0.65f},
                                    {"seed", 1.0f},
                                    {"channel", 1.0f}};
        basslineGen.presets = {
            preset("tech_house", "Tech House Bounce",
                   json{{"genre", "tech_house"}, {"seed", 3.0f}}),
            preset("techno", "Techno Peak Drive",
                   json{{"genre", "techno"}, {"seed", 1.0f}}),
            preset("melodic_techno", "Melodic Techno Rolling",
                   json{{"genre", "melodic_techno"}, {"seed", 5.0f}, {"density", 0.62f}}),
            preset("dubstep", "Dubstep Growl",
                   json{{"genre", "dubstep"}, {"seed", 2.0f}}),
            preset("drum_and_bass", "Drum & Bass Sub",
                   json{{"genre", "drum_and_bass"}, {"seed", 4.0f}}),
            preset("trance", "Trance Offbeat",
                   json{{"genre", "trance"}, {"seed", 7.0f}}),
            preset("afro_house", "Afro House Groove",
                   json{{"genre", "afro_house"}, {"seed", 6.0f}}),
            preset("hard_dance", "Hard Dance Drive",
                   json{{"genre", "hard_dance"}, {"seed", 8.0f}}),
        };
        out.push_back(basslineGen);

        SourceFamily physPlucks;
        physPlucks.id = "physics_plucks";
        physPlucks.name = "Bouncing Plucks & Ribbon";
        physPlucks.section = "av_melody";
        physPlucks.engine = "nodes";
        physPlucks.generator = "audio_ribbon";
        physPlucks.defaults = json{{"mode", "ribbon_3d"},
                                   {"color_a", "#80FFD2"},
                                   {"color_b", "#B18CFF"},
                                   {"layers", 6.0f},
                                   {"amp", 1.15f},
                                   {"thickness", 2.2f},
                                   {"speed", 1.0f},
                                   {"glow", 0.60f},
                                   {"backdrop_opacity", 0.0f},
                                   {"background", "#08090C"}};
        physPlucks.presets = {
            preset("karplus-waves", "Karplus Granular Waves",
                   json{{"mode", "ribbon_3d"}, {"color_a", "#80FFD2"}, {"color_b", "#B18CFF"}}),
            preset("laser-lissajous", "Laser Lissajous Plucks",
                   json{{"mode", "lissajous_xy"}, {"color_a", "#5DFF00"}, {"color_b", "#80FFD2"}}),
        };
        out.push_back(physPlucks);

        SourceFamily arpSuper;
        arpSuper.id = "arp_superformula";
        arpSuper.name = "Berlin Arp Superformula";
        arpSuper.section = "av_melody";
        arpSuper.engine = "nodes";
        arpSuper.generator = "lsystem";
        arpSuper.defaults = json{{"mode", "gielis_supershape"},
                                 {"iterations", 4.0f},
                                 {"angle", 32.0f},
                                 {"growth", 0.90f},
                                 {"symmetry", 6.0f},
                                 {"speed", 0.75f},
                                 {"line_width", 1.9f},
                                 {"color", "#80FFD2"},
                                 {"tip_color", "#B18CFF"},
                                 {"backdrop_opacity", 0.0f},
                                 {"background", "#08090C"}};
        arpSuper.presets = {
            preset("sacred-arp", "Sacred Arp Mandala",
                   json{{"mode", "gielis_supershape"}, {"symmetry", 6.0f}, {"color", "#80FFD2"}}),
            preset("crystal-canopy", "Crystal Chime Canopy",
                   json{{"mode", "crystal_snowflake"}, {"symmetry", 6.0f}, {"color", "#6EC6FF"}}),
        };
        out.push_back(arpSuper);

        // --- Batch 1 pop-art/comic visual presets ------------------------------------
        SourceFamily popPatternFam;
        popPatternFam.id = "pop_pattern";
        popPatternFam.name = "Pop Patterns";
        popPatternFam.section = "video";
        popPatternFam.engine = "nodes";
        popPatternFam.generator = "pop_pattern";
        popPatternFam.defaults = json{{"mode", "comic_sunburst"},
                                      {"color_a_mode", "solid"},
                                      {"color_a", "#FFE600"},
                                      {"color_b_mode", "solid"},
                                      {"color_b", "#FF1E3C"},
                                      {"color_c_mode", "solid"},
                                      {"color_c", "#2B6BFF"},
                                      {"ink_color", "#0A0A0C"},
                                      {"background", "#0A0A0C"},
                                      {"density", 18.0f},
                                      {"speed", 0.25f},
                                      {"angle", 0.0f},
                                      {"warp", 0.35f},
                                      {"seed", 7.0f},
                                      {"backdrop_opacity", 1.0f}};
        popPatternFam.presets = {
            preset("spider-sunburst", "Spider-Verse Sunburst",
                   json{{"mode", "comic_sunburst"}, {"color_a", "#FFE600"},
                        {"color_b", "#FF1E3C"}, {"color_c", "#2B6BFF"},
                        {"ink_color", "#0A0A0C"}, {"background", "#0A0A0C"},
                        {"density", 22.0f}, {"speed", 0.35f}, {"warp", 0.30f}}),
            preset("seigaiha-ink", "Seigaiha Ink Waves",
                   json{{"mode", "seigaiha_waves"}, {"color_a", "#F4EFE4"},
                        {"color_b", "#FF2E93"}, {"color_c", "#FFFFFF"},
                        {"ink_color", "#0B0B0D"}, {"background", "#0B0B0D"},
                        {"density", 18.0f}, {"speed", 0.25f}, {"warp", 0.25f}}),
            preset("acid-hazard", "Acid Hazard Stripes",
                   json{{"mode", "hazard_stripes"}, {"color_a", "#FFE600"},
                        {"color_b", "#FF2E93"}, {"color_c", "#FFFFFF"},
                        {"ink_color", "#0A0A0A"}, {"background", "#FFE600"},
                        {"density", 16.0f}, {"speed", 0.40f}, {"angle", 45.0f},
                        {"warp", 0.45f}}),
            preset("city-bokeh", "Radial City Bokeh",
                   json{{"mode", "radial_city_bokeh"}, {"color_a", "#1E5BFF"},
                        {"color_b", "#FF2E93"}, {"color_c", "#66D9FF"},
                        {"ink_color", "#0B1033"}, {"background", "#F4F0E8"},
                        {"density", 14.0f}, {"speed", 0.35f}, {"warp", 0.45f}}),
            preset("warped-pop", "Warped Pop Grid",
                   json{{"mode", "warped_op_grid"}, {"color_a", "#2B6BFF"},
                        {"color_b", "#FF2E93"}, {"color_c", "#C9FF3D"},
                        {"ink_color", "#0A0A0C"}, {"background", "#0A0A0C"},
                        {"density", 12.0f}, {"speed", 0.35f}, {"warp", 0.48f}}),
        };
        out.push_back(popPatternFam);

        SourceFamily stickerCutoutFam;
        stickerCutoutFam.id = "sticker_cutout";
        stickerCutoutFam.name = "Sticker Cutout";
        stickerCutoutFam.section = "video";
        stickerCutoutFam.engine = "nodes";
        stickerCutoutFam.generator = "sticker_cutout";
        stickerCutoutFam.defaults = json{{"mode", "grid"},
                                         {"color_a", "#FFE600"},
                                         {"color_b", "#B18CFF"},
                                         {"background", "#0A0A0C"},
                                         {"ink", "#0A0A0C"},
                                         {"spacing", 20.0f},
                                         {"size", 30.0f},
                                         {"opacity", 1.0f},
                                         {"seed", 7.0f}};
        stickerCutoutFam.presets = {
            preset("grid-sticker", "Grid Sticker",
                   json{{"mode", "grid"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}}),
            preset("random-sticker", "Random Sticker",
                   json{{"mode", "random"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}, {"seed", 42.0f}}),
            preset("aligned-sticker", "Aligned Sticker",
                   json{{"mode", "aligned"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}}),
        };
        out.push_back(stickerCutoutFam);

        SourceFamily collagePatchworkFam;
        collagePatchworkFam.id = "collage_patchwork";
        collagePatchworkFam.name = "Collage Patchwork";
        collagePatchworkFam.section = "video";
        collagePatchworkFam.engine = "nodes";
        collagePatchworkFam.generator = "collage_patchwork";
        collagePatchworkFam.defaults = json{{"mode", "grid"},
                                             {"color_a", "#80FFD2"},
                                             {"color_b", "#B18CFF"},
                                             {"background", "#0A0A0C"},
                                             {"ink", "#0A0A0C"},
                                             {"gridSize", 40.0f},
                                             {"variation", 15.0f},
                                             {"rotation", 0.0f},
                                             {"spacing", 5.0f},
                                             {"opacity", 1.0f},
                                             {"seed", 7.0f}};
        collagePatchworkFam.presets = {
            preset("grid-patches", "Grid Patches",
                   json{{"mode", "grid"}, {"color_a", "#80FFD2"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"gridSize", 40.0f}, {"variation", 15.0f}}),
            preset("random-patches", "Random Patches",
                   json{{"mode", "random"}, {"color_a", "#80FFD2"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"gridSize", 40.0f}, {"variation", 15.0f}, {"seed", 13.0f}}),
            preset("brick-wall", "Brick Wall",
                   json{{"mode", "brick"}, {"color_a", "#80FFD2"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"gridSize", 40.0f}, {"variation", 15.0f}}),
            preset("organic-shape", "Organic Shapes",
                   json{{"mode", "organic"}, {"color_a", "#80FFD2"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"gridSize", 40.0f}, {"variation", 15.0f}, {"seed", 27.0f}}),
        };
        out.push_back(collagePatchworkFam);

        SourceFamily diagramHUDFam;
        diagramHUDFam.id = "diagram_hud";
        diagramHUDFam.name = "Diagram HUD";
        diagramHUDFam.section = "video";
        diagramHUDFam.engine = "nodes";
        diagramHUDFam.generator = "diagram_hud";
        diagramHUDFam.defaults = json{{"mode", "resolution"},
                                      {"width", 192.0f},
                                      {"height", 192.0f},
                                      {"fontSize", 18.0f},
                                      {"padding", 12.0f},
                                      {"showResolution", true},
                                      {"showAspect", true},
                                      {"showFPS", false},
                                      {"showNodeCount", false}};
        diagramHUDFam.presets = {
            preset("resolution", "Resolution",
                   json{{"mode", "resolution"}, {"width", 192.0f}, {"height", 192.0f}}),
            preset("colour-swatch", "Colour Swatch",
                   json{{"mode", "colour_swatch"}, {"width", 300.0f}, {"height", 200.0f}}),
            preset("frame-info", "Frame Info",
                   json{{"mode", "frame_info"}, {"width", 192.0f}, {"height", 192.0f},
                        {"showResolution", true}, {"showAspect", true}, {"showFPS", true}}),
        };
        out.push_back(diagramHUDFam);

        // --- Sticker Patchwork presets ---
        // Add Sticker Patchwork preset to sticker_cutout family
        stickerCutoutFam.presets = {
            preset("grid-sticker", "Grid Sticker",
                   json{{"mode", "grid"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}}),
            preset("random-sticker", "Random Sticker",
                   json{{"mode", "random"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}, {"seed", 42.0f}}),
            preset("aligned-sticker", "Aligned Sticker",
                   json{{"mode", "aligned"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 20.0f}, {"size", 30.0f}}),
            preset("sticker-patchwork", "Sticker Patchwork",
                   json{{"mode", "grid"}, {"color_a", "#FFE600"},
                        {"color_b", "#B18CFF"}, {"background", "#0A0A0C"},
                        {"ink", "#0A0A0C"}, {"spacing", 25.0f}, {"size", 40.0f}, {"variation", 20.0f}}),
        };

        // --- Cosmic Astrolabe preset ---
        // Add Cosmic Astrolabe preset diagram_hud family
        diagramHUDFam.presets = {
            preset("resolution", "Resolution",
                   json{{"mode", "resolution"}, {"width", 192.0f}, {"height", 192.0f}}),
            preset("colour-swatch", "Colour Swatch",
                   json{{"mode", "colour_swatch"}, {"width", 300.0f}, {"height", 200.0f}}),
            preset("frame-info", "Frame Info",
                   json{{"mode", "frame_info"}, {"width", 192.0f}, {"height", 192.0f},
                        {"showResolution", true}, {"showAspect", true}, {"showFPS", true}}),
            preset("cosmic-astrolabe", "Cosmic Astrolabe",
                   json{{"mode", "resolution"}, {"width", 400.0f}, {"height", 400.0f},
                        {"showResolution", true}, {"showAspect", true}, {"fontSize", 24.0f},
                        {"padding", 20.0f}}),
        };

        out.push_back(stickerCutoutFam);

        SourceFamily spiderPortal;
        spiderPortal.id = "spider_verse_portal";
        spiderPortal.name = "Spider-Verse Portal";
        spiderPortal.section = "video";
        spiderPortal.engine = "nodes";
        spiderPortal.generator = "comic_ink";
        spiderPortal.defaults = json{{"mode", "comic_ink"},
                                     {"amount", 0.90f},
                                     {"posterize", 4.0f},
                                     {"ink", 0.80f},
                                     {"edge_width", 1.6f},
                                     {"halftone", 0.60f},
                                     {"dot_size", 7.0f},
                                     {"misregistration", 5.0f},
                                     {"ink_color", "#08080A"},
                                     {"rim_color", "#FF2E93"},
                                     {"tint_a", "#120A2A"},
                                     {"tint_b", "#FFE600"},
                                     {"threshold", 0.20f}};
        spiderPortal.presets = {
            preset("spider-burst", "Spider-Verse Burst",
                   json{{"ink", 0.85f}, {"halftone", 0.68f}, {"misregistration", 6.0f},
                        {"rim_color", "#FF2E93"}, {"tint_b", "#FFE600"}}),
            preset("neon-manga", "Neon Manga Portal",
                   json{{"ink", 0.75f}, {"halftone", 0.48f}, {"misregistration", 4.0f},
                        {"posterize", 5.0f}, {"rim_color", "#2B6BFF"},
                        {"tint_b", "#C9FF3D"}}),
        };
        out.push_back(spiderPortal);

        SourceFamily acidChrome;
        acidChrome.id = "acid_chrome";
        acidChrome.name = "Acid Chrome Alert";
        acidChrome.section = "video";
        acidChrome.engine = "nodes";
        acidChrome.generator = "metaballs";
        acidChrome.defaults = json{{"style", "chrome_splatter"},
                                   {"blobs", 7.0f},
                                   {"radius", 0.52f},
                                   {"threshold", 0.50f},
                                   {"spread", 0.58f},
                                   {"pulse", 0.25f},
                                   {"speed", 1.05f},
                                   {"outline_only", false},
                                   {"color_a", "#F4F4F4"},
                                   {"color_b", "#0A0A0C"},
                                   {"accent", "#FFE600"},
                                   {"splat_color", "#FF2E93"},
                                   {"backdrop_opacity", 0.0f}};
        acidChrome.presets = {
            preset("acid-alert", "Acid Chrome Alert",
                   json{{"style", "chrome_splatter"}, {"color_a", "#F4F4F4"},
                        {"color_b", "#0A0A0C"}, {"accent", "#FFE600"},
                        {"splat_color", "#FF2E93"}, {"speed", 1.15f}}),
            preset("hazard-splatter", "Hazard Ink Splatter",
                   json{{"style", "ink_splatter"}, {"color_a", "#FF2E93"},
                        {"color_b", "#0A0A0C"}, {"accent", "#FFE600"},
                        {"splat_color", "#FFE600"}, {"blobs", 6.0f}, {"speed", 0.95f}}),
        };
        out.push_back(acidChrome);

        return out;
    }();
    return families;
}

const SourceFamily* findSourceFamily(const std::string& id) {
    for (const SourceFamily& family : sourceFamilies())
        if (family.id == id) return &family;
    return nullptr;
}

json familyPresetParams(const SourceFamily& family, const std::string& presetId) {
    json params = family.defaults;
    for (const SourceFamilyPreset& entry : family.presets) {
        if (entry.id != presetId || !entry.params.is_object()) continue;
        for (const auto& [key, value] : entry.params.items()) params[key] = value;
        break;
    }
    return params;
}

json familySettings(const SourceFamily& family, const std::string& presetId, double bpm,
                    int width, int height) {
    NodeGraph graph;
    if (family.id == "drum_visual") {
        const json patParams = familyPresetParams(family, presetId);
        const std::string accentColor = patParams.value("color", std::string("#80FFD2"));
        std::string patternStyle = "syntetika_808";
        std::string coreShape = "circle";
        float rDen = 0.25f;
        float swing = 0.0f;
        float seed = 1.0f;
        float kitSeed = 0.0f;
        float widen = 18.0f;
        if (presetId == "cyber-grid") {
            patternStyle = "four_on_floor";
            coreShape = "rect";
            rDen = 0.30f;
            seed = 3.0f;
            kitSeed = 2.0f;
            widen = 32.0f;
        } else if (presetId == "gamelan-pulse") {
            patternStyle = "gamelan_ketawang";
            rDen = 0.28f;
            swing = 0.10f;
            seed = 7.0f;
            kitSeed = 5.0f;
            widen = 24.0f;
        } else if (presetId == "industrial-slam") {
            patternStyle = "trap_hat";
            coreShape = "rect";
            rDen = 0.38f;
            seed = 11.0f;
            kitSeed = 9.0f;
            widen = 45.0f;
        }

        // 1. Drum Sequencer (ported from Syntetika-Studio StepSequencer / drumsequencer)
        NodeGraphNode seq;
        seq.id = 1;
        seq.type = "drum_sequencer";
        seq.x = 60.0f;
        seq.y = 60.0f;
        if (const NodeTypeSpec* sSpec = findNodeType("drum_sequencer"))
            seq.params = defaultParams(*sSpec);
        seq.params["pattern_style"] = patternStyle;
        seq.params["step_interval"] = "16n";
        seq.params["measures"] = 1.0f;
        seq.params["rows"] = 8.0f;
        seq.params["velocity_type"] = "normal";
        seq.params["vel"] = 0.85f;
        seq.params["r_den"] = rDen;
        seq.params["r_amt"] = 1.0f;
        seq.params["swing"] = swing;
        seq.params["seed"] = seed;
        {
            DrumSequencerEngine initEng;
            initEng.configure(drumSequencerConfigFromJson(seq.params, seq.data));
            drumSequencerGridToJson(initEng.config(), seq.data);
        }

        // 2. Drum Player (ported from Syntetika-Studio DrumPlayer / drumplayer, 16-pad 808kit WAV sampler)
        NodeGraphNode drum;
        drum.id = 2;
        drum.type = "drum_player";
        drum.x = 400.0f;
        drum.y = 60.0f;
        if (const NodeTypeSpec* dSpec = findNodeType("drum_player"))
            drum.params = defaultParams(*dSpec);
        drum.params["vol"] = 1.15f;
        drum.params["speed"] = 1.0f;
        drum.params["speed_rnd"] = 0.02f;
        drum.params["kit_seed"] = kitSeed;
        drum.params["widen"] = widen;

        // 3. Audio Output
        NodeGraphNode audOut;
        audOut.id = 3;
        audOut.type = "audio_output";
        audOut.x = 680.0f;
        audOut.y = 60.0f;
        if (const NodeTypeSpec* aSpec = findNodeType("audio_output"))
            audOut.params = defaultParams(*aSpec);
        audOut.params["gain"] = 0.90f;

        // 4. Pattern generator (full-canvas rings / lines / spiral, never cropped by Transform)
        NodeGraphNode pattern;
        pattern.id = 4;
        pattern.type = "pattern";
        pattern.x = 400.0f;
        pattern.y = 260.0f;
        pattern.params = patParams;

        // 5. Shape beat core (expands on every Kick/Snare hit via drum_player.env)
        NodeGraphNode shape;
        shape.id = 5;
        shape.type = "shape";
        shape.x = 400.0f;
        shape.y = 440.0f;
        shape.params = json{{"shape", coreShape},
                            {"color", accentColor},
                            {"size", 0.22f}};

        // 6. Transform (scales and rotates the beat-core Shape, not the background canvas!)
        NodeGraphNode xform;
        xform.id = 6;
        xform.type = "transform";
        xform.x = 640.0f;
        xform.y = 440.0f;
        xform.params = json{{"pos_x", 0.0f},
                            {"pos_y", 0.0f},
                            {"scale", 100.0f},
                            {"rotation", 0.0f}};

        // 7. Additive Blend (Full-Canvas Pattern + Transformed Beat-Core Shape)
        NodeGraphNode blend;
        blend.id = 7;
        blend.type = "blend";
        blend.x = 860.0f;
        blend.y = 320.0f;
        blend.params = json{{"mode", "add"}, {"opacity", 0.92f}};

        // 8. Visual Output
        NodeGraphNode output;
        output.id = 8;
        output.type = "output";
        output.x = 1080.0f;
        output.y = 320.0f;

        graph.nodes = {seq, drum, audOut, pattern, shape, xform, blend, output};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "out", 3, "in"},
            NodeGraphCable{2, "env", 4, "spacing"},
            NodeGraphCable{1, "mod", 4, "angle"},
            NodeGraphCable{2, "env", 5, "size"},
            NodeGraphCable{5, "out", 6, "in"},
            NodeGraphCable{2, "env", 6, "scale"},
            NodeGraphCable{1, "mod", 6, "rotation"},
            NodeGraphCable{4, "out", 7, "a"},
            NodeGraphCable{6, "out", 7, "b"},
            NodeGraphCable{7, "out", 8, "in"},
        };
        graph.setExposed(1, "pattern_style", true);
        graph.setExposed(1, "r_den", true);
        graph.setExposed(1, "swing", true);
        graph.setExposed(2, "kit_seed", true);
        graph.setExposed(2, "speed", true);
        graph.setExposed(4, "color", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    auto makeNode = [](uint32_t id, const char* type, float x, float y) {
        NodeGraphNode n;
        n.id = id;
        n.type = type;
        n.x = x;
        n.y = y;
        if (const NodeTypeSpec* s = findNodeType(type)) n.params = defaultParams(*s);
        return n;
    };

    if (family.id == "spider_verse_portal") {
        const bool neon = presetId == "neon-manga";
        NodeGraphNode pattern = makeNode(1, "pop_pattern", 40.0f, 60.0f);
        pattern.params["mode"] = "comic_sunburst";
        pattern.params["color_a"] = neon ? "#C9FF3D" : "#FFE600";
        pattern.params["color_b"] = neon ? "#FF2E93" : "#FF1E3C";
        pattern.params["color_c"] = "#2B6BFF";
        pattern.params["ink_color"] = "#0A0A0C";
        pattern.params["background"] = neon ? "#08081A" : "#0A0A0C";
        pattern.params["density"] = neon ? 18.0f : 20.0f;
        pattern.params["speed"] = neon ? 0.45f : 0.35f;
        pattern.params["warp"] = neon ? 0.40f : 0.30f;
        pattern.params["backdrop_opacity"] = 1.0f;

        NodeGraphNode focal = makeNode(2, "lsystem", 40.0f, 340.0f);
        focal.params["mode"] = "gielis_supershape";
        focal.params["iterations"] = 5.0f;
        focal.params["angle"] = neon ? 28.0f : 34.0f;
        focal.params["growth"] = 0.92f;
        focal.params["symmetry"] = neon ? 8.0f : 6.0f;
        focal.params["speed"] = 0.85f;
        focal.params["line_width"] = 3.0f;
        focal.params["color"] = neon ? "#FFE600" : "#FFF4D6";
        focal.params["tip_color"] = neon ? "#FF2E93" : "#2B6BFF";
        focal.params["backdrop_opacity"] = 0.0f;

        NodeGraphNode blend = makeNode(3, "blend", 360.0f, 180.0f);
        blend.params["mode"] = "screen";
        blend.params["opacity"] = 1.0f;

        NodeGraphNode comic = makeNode(4, "comic_ink", 620.0f, 180.0f);
        const json comicParams = familyPresetParams(family, presetId);
        for (const auto& [key, value] : comicParams.items()) comic.params[key] = value;

        NodeGraphNode out = makeNode(5, "output", 900.0f, 180.0f);

        graph.nodes = {pattern, focal, blend, comic, out};
        graph.cables = {
            NodeGraphCable{1, "out", 3, "a"},
            NodeGraphCable{2, "out", 3, "b"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
        };
        graph.setExposed(1, "mode", true);
        graph.setExposed(1, "density", true);
        graph.setExposed(2, "symmetry", true);
        graph.setExposed(4, "ink", true);
        graph.setExposed(4, "halftone", true);
        graph.setExposed(4, "misregistration", true);
        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "acid_chrome") {
        const bool splatter = presetId == "hazard-splatter";
        NodeGraphNode pattern = makeNode(1, "pop_pattern", 40.0f, 60.0f);
        pattern.params["mode"] = "hazard_stripes";
        pattern.params["color_a"] = "#FFE600";
        pattern.params["color_b"] = splatter ? "#FFE600" : "#FF2E93";
        pattern.params["color_c"] = "#FFFFFF";
        pattern.params["ink_color"] = "#0A0A0A";
        pattern.params["background"] = "#FFE600";
        pattern.params["density"] = 16.0f;
        pattern.params["speed"] = 0.45f;
        pattern.params["angle"] = 45.0f;
        pattern.params["warp"] = 0.48f;
        pattern.params["backdrop_opacity"] = 1.0f;

        NodeGraphNode blobs = makeNode(2, "metaballs", 40.0f, 340.0f);
        const json mbParams = familyPresetParams(family, presetId);
        for (const auto& [key, value] : mbParams.items()) blobs.params[key] = value;
        blobs.params["backdrop_opacity"] = 0.0f;

        NodeGraphNode blend = makeNode(3, "blend", 400.0f, 180.0f);
        blend.params["mode"] = "normal";
        blend.params["opacity"] = 1.0f;

        NodeGraphNode comic = makeNode(4, "comic_ink", 660.0f, 180.0f);
        comic.params["mode"] = "comic_ink";
        comic.params["amount"] = 0.86f;
        comic.params["posterize"] = 5.0f;
        comic.params["ink"] = splatter ? 0.48f : 0.58f;
        comic.params["edge_width"] = 1.6f;
        comic.params["halftone"] = splatter ? 0.55f : 0.40f;
        comic.params["dot_size"] = 8.0f;
        comic.params["misregistration"] = splatter ? 3.0f : 4.0f;
        comic.params["ink_color"] = "#070707";
        comic.params["rim_color"] = splatter ? "#FF2E93" : "#FFE600";
        comic.params["tint_a"] = "#0A0A0A";
        comic.params["tint_b"] = "#FFE600";
        comic.params["threshold"] = 0.24f;

        NodeGraphNode out = makeNode(5, "output", 940.0f, 180.0f);
        graph.nodes = {pattern, blobs, blend, comic, out};
        graph.cables = {
            NodeGraphCable{1, "out", 3, "a"},
            NodeGraphCable{2, "out", 3, "b"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
        };
        graph.setExposed(1, "angle", true);
        graph.setExposed(2, "style", true);
        graph.setExposed(2, "speed", true);
        graph.setExposed(4, "halftone", true);
        graph.setExposed(4, "misregistration", true);
        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "euclidean_gamelan") {
        // Euclidean Sequencer -> Chorder (Gamelan Kempyung) -> Metallic Resonator -> Freeverb -> Audio Out
        // + Voronoi/Plexus -> Kaleidoscope -> Output
        NodeGraphNode euc = makeNode(1, "euclidean_sequencer", 60.0f, 60.0f);
        euc.params["steps0"] = 16.0f;
        euc.params["onsets0"] = 5.0f;
        euc.params["note0"] = 50.0f;
        euc.params["steps1"] = 12.0f;
        euc.params["onsets1"] = 3.0f;
        euc.params["note1"] = 57.0f;
        euc.params["steps2"] = 8.0f;
        euc.params["onsets2"] = 3.0f;
        euc.params["note2"] = 62.0f;
        euc.params["steps3"] = 10.0f;
        euc.params["onsets3"] = 2.0f;
        euc.params["note3"] = 69.0f;

        NodeGraphNode chorder = makeNode(2, "chorder", 400.0f, 60.0f);
        chorder.params["chord_type"] = "gamelan_kempyung";
        chorder.params["scale"] = "pelog";
        chorder.params["strum"] = 24.0f;

        NodeGraphNode metallic = makeNode(3, "metallic", 660.0f, 60.0f);
        metallic.params["material"] =
            (presetId == "tibetan-mandala") ? "tibetan_bowl" : "gamelan_bronze";
        metallic.params["decay"] = 2.1f;

        NodeGraphNode verb = makeNode(4, "reverb", 920.0f, 60.0f);
        verb.params["room_size"] = 0.84f;
        verb.params["wet"] = 0.42f;

        NodeGraphNode audOut = makeNode(5, "audio_output", 1180.0f, 60.0f);
        audOut.params["gain"] = 0.88f;

        NodeGraphNode vor = makeNode(6, "voronoi", 400.0f, 320.0f);
        vor.params = familyPresetParams(family, presetId);

        NodeGraphNode kal = makeNode(7, "kaleidoscope", 680.0f, 320.0f);
        kal.params["segments"] = 6.0f;
        kal.params["speed"] = 0.35f;

        NodeGraphNode out = makeNode(8, "output", 960.0f, 320.0f);

        graph.nodes = {euc, chorder, metallic, verb, audOut, vor, kal, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "midi", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
            NodeGraphCable{3, "env", 6, "pulse"},
            NodeGraphCable{6, "out", 7, "in"},
            NodeGraphCable{1, "mod", 7, "angle"},
            NodeGraphCable{7, "out", 8, "in"},
        };
        graph.setExposed(3, "material", true);
        graph.setExposed(3, "decay", true);
        graph.setExposed(4, "wet", true);
        graph.setExposed(6, "color", true);
        graph.setExposed(7, "segments", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "acid_tunnel") {
        // M185 Sequencer -> Note Echo -> Model D Moog Synth -> Sidechain Pumper -> Audio Out
        // + Parametric 3D -> Feedback Trails (Infinite Tunnel) -> Output
        NodeGraphNode m185 = makeNode(1, "m185_sequencer", 60.0f, 60.0f);
        m185.params["preset"] = "acid_303";
        m185.params["interval"] = "16n";
        m185.params["octave"] = 2.0f;

        NodeGraphNode echo = makeNode(2, "note_echo", 390.0f, 60.0f);
        echo.params["echoes"] = 2.0f;
        echo.params["interval"] = "8nt";
        echo.params["vel_decay"] = 0.62f;
        // Keep echoes on the master beat grid so the visual/audio sync check is exact.
        echo.params["humanize"] = 0.0f;

        NodeGraphNode moog = makeNode(3, "model_d", 650.0f, 60.0f);
        moog.params["cutoff"] = 950.0f;
        moog.params["resonance"] = 0.58f;
        moog.params["filter_drive"] = 0.35f;
        moog.params["filter_env"] = 0.72f;

        NodeGraphNode pump = makeNode(4, "pumper", 910.0f, 60.0f);
        pump.params["interval"] = "4n";
        pump.params["amount"] = 0.72f;

        NodeGraphNode audOut = makeNode(5, "audio_output", 1170.0f, 60.0f);
        audOut.params["gain"] = 0.85f;

        NodeGraphNode p3d = makeNode(6, "parametric_3d", 400.0f, 320.0f);
        p3d.params = familyPresetParams(family, presetId);

        NodeGraphNode trails = makeNode(7, "trails", 690.0f, 320.0f);
        trails.params["mode"] = "infinite_tunnel";
        trails.params["decay"] = 0.76f;
        trails.params["echoes"] = 6.0f;
        trails.params["zoom"] = 90.0f;
        trails.params["rotation"] = 9.0f;

        NodeGraphNode out = makeNode(8, "output", 960.0f, 320.0f);

        graph.nodes = {m185, echo, moog, pump, audOut, p3d, trails, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "midi", 3, "in"},
            NodeGraphCable{1, "mod", 3, "cutoff"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
            NodeGraphCable{3, "env", 6, "morph"},
            NodeGraphCable{6, "out", 7, "in"},
            NodeGraphCable{4, "env", 7, "zoom"},
            NodeGraphCable{7, "out", 8, "in"},
        };
        graph.setExposed(1, "preset", true);
        graph.setExposed(3, "cutoff", true);
        graph.setExposed(3, "resonance", true);
        graph.setExposed(6, "shape", true);
        graph.setExposed(7, "decay", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "physics_plucks") {
        // Bouncing Balls -> Arpeggiator -> Karplus-Strong Pluck -> Live Granulator -> Multitap Delay -> Audio Out
        // + Audio Ribbon + Metaballs -> Blend -> Output
        NodeGraphNode balls = makeNode(1, "bouncing_balls", 60.0f, 60.0f);
        balls.params["balls"] = 4.0f;
        balls.params["gravity"] = 1.3f;
        balls.params["bounciness"] = 0.80f;
        balls.params["scale"] = "pentatonic";

        NodeGraphNode arp = makeNode(2, "arpeggiator", 380.0f, 60.0f);
        arp.params["mode"] = "up_down";
        arp.params["interval"] = "16n";
        arp.params["octaves"] = 2.0f;

        NodeGraphNode pluck = makeNode(3, "karplus_strong", 640.0f, 60.0f);
        pluck.params["feedback"] = 0.988f;
        pluck.params["filter"] = 0.85f;

        NodeGraphNode gran = makeNode(4, "granulator", 900.0f, 60.0f);
        gran.params["octaves"] = true;
        gran.params["wet"] = 0.42f;

        NodeGraphNode audOut = makeNode(5, "audio_output", 1160.0f, 60.0f);
        audOut.params["gain"] = 0.88f;

        NodeGraphNode ribbon = makeNode(6, "shape", 400.0f, 300.0f);
        ribbon.params["shape"] = "circle";
        ribbon.params["color"] = "#80FFD2";
        ribbon.params["size"] = 0.32f;

        NodeGraphNode meta = makeNode(7, "metaballs", 400.0f, 480.0f);
        meta.params["outline_only"] = true;
        meta.params["blobs"] = 6.0f;

        NodeGraphNode blend = makeNode(8, "blend", 700.0f, 380.0f);
        blend.params["mode"] = "add";
        blend.params["opacity"] = 0.85f;

        NodeGraphNode out = makeNode(9, "output", 960.0f, 380.0f);

        graph.nodes = {balls, arp, pluck, gran, audOut, ribbon, meta, blend, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "midi", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
            NodeGraphCable{3, "env", 6, "size"},
            NodeGraphCable{1, "mod", 7, "pulse"},
            NodeGraphCable{6, "out", 8, "a"},
            NodeGraphCable{7, "out", 8, "b"},
            NodeGraphCable{8, "out", 9, "in"},
        };
        graph.setExposed(1, "gravity", true);
        graph.setExposed(1, "bounciness", true);
        graph.setExposed(3, "feedback", true);
        graph.setExposed(4, "wet", true);
        graph.setExposed(6, "size", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "euclidean_drums") {
        // Euclidean Sequencer (4-ring drum pads 0..3) -> Drum Player (808kit WAV) -> Transient Shaper -> Audio Out
        // + Voronoi & Plexus -> Output
        NodeGraphNode euc = makeNode(1, "euclidean_sequencer", 60.0f, 60.0f);
        euc.params["steps0"] = 16.0f;
        euc.params["onsets0"] = 5.0f;
        euc.params["note0"] = 0.0f;
        euc.params["steps1"] = 16.0f;
        euc.params["onsets1"] = 2.0f;
        euc.params["rotation1"] = 4.0f;
        euc.params["note1"] = 1.0f;
        euc.params["steps2"] = 12.0f;
        euc.params["onsets2"] = 7.0f;
        euc.params["note2"] = 2.0f;
        euc.params["steps3"] = 8.0f;
        euc.params["onsets3"] = 3.0f;
        euc.params["note3"] = 7.0f;

        NodeGraphNode dp = makeNode(2, "drum_player", 400.0f, 60.0f);
        dp.params["vol"] = 1.15f;
        dp.params["kit_seed"] = (presetId == "tribal-euclid") ? 6.0f : 1.0f;
        dp.params["widen"] = 28.0f;

        NodeGraphNode ts = makeNode(3, "transient_shaper", 690.0f, 60.0f);
        ts.params["attack"] = 0.48f;
        ts.params["sustain"] = 0.10f;

        NodeGraphNode audOut = makeNode(4, "audio_output", 950.0f, 60.0f);
        audOut.params["gain"] = 0.90f;

        NodeGraphNode vor = makeNode(5, "voronoi", 400.0f, 320.0f);
        vor.params = familyPresetParams(family, presetId);

        NodeGraphNode out = makeNode(6, "output", 720.0f, 320.0f);

        graph.nodes = {euc, dp, ts, audOut, vor, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "out", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{3, "env", 5, "pulse"},
            NodeGraphCable{5, "out", 6, "in"},
        };
        graph.setExposed(1, "onsets0", true);
        graph.setExposed(1, "onsets2", true);
        graph.setExposed(2, "kit_seed", true);
        graph.setExposed(3, "attack", true);
        graph.setExposed(5, "color", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "wavetable_bass") {
        // Multi-Mode Sequencer (Bassline) -> Wavetable Synth -> Beat Stutter -> Sidechain Pumper -> Audio Out
        // + Audio Displace & Spectrum -> Output
        NodeGraphNode seq = makeNode(1, "sequencer", 60.0f, 60.0f);
        seq.params["mode"] = "bassline";
        seq.params["scale"] = "minor";
        seq.params["pitch_min"] = 36.0f;
        seq.params["pitch_max"] = 48.0f;
        seq.params["pad_x"] = 0.68f;
        seq.params["pad_y"] = 0.45f;
        // Keep generated notes on the exact 16th grid (no random micro-timing offset) so
        // the template locks tightly to the master transport / metronome.
        seq.params["micro_timing"] = 0.0f;

        NodeGraphNode wt = makeNode(2, "wavetable", 400.0f, 60.0f);
        wt.params["table"] = (presetId == "fm-waterfall") ? "fm_metallic" : "digital_grit";
        wt.params["unison"] = 3.0f;
        wt.params["detune"] = 0.28f;
        wt.params["cutoff"] = 1450.0f;

        NodeGraphNode stut = makeNode(3, "stutter", 660.0f, 60.0f);
        stut.params["interval"] = "16n";
        stut.params["chance"] = 0.22f;

        NodeGraphNode pump = makeNode(4, "pumper", 920.0f, 60.0f);
        pump.params["interval"] = "4n";
        pump.params["amount"] = 0.76f;

        NodeGraphNode audOut = makeNode(5, "audio_output", 1180.0f, 60.0f);
        audOut.params["gain"] = 0.86f;

        NodeGraphNode disp = makeNode(6, "audio_displace", 400.0f, 320.0f);
        disp.params = familyPresetParams(family, presetId);

        NodeGraphNode out = makeNode(7, "output", 720.0f, 320.0f);

        graph.nodes = {seq, wt, stut, pump, audOut, disp, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{1, "mod", 2, "pos_mod"},
            NodeGraphCable{2, "out", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
            NodeGraphCable{4, "out", 6, "audio"},
            NodeGraphCable{2, "env", 6, "amount"},
            NodeGraphCable{6, "out", 7, "in"},
        };
        graph.setExposed(1, "pad_x", true);
        graph.setExposed(2, "table", true);
        graph.setExposed(2, "wave_pos", true);
        graph.setExposed(2, "cutoff", true);
        graph.setExposed(6, "mode", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "bassline_generator") {
        // Bassline Generator -> Audio Output, plus a beat-reactive Pattern Spiral -> Output.
        NodeGraphNode bass = makeNode(1, "bassline_generator", 60.0f, 80.0f);
        bass.params = familyPresetParams(family, presetId);

        NodeGraphNode audOut = makeNode(2, "audio_output", 470.0f, 80.0f);
        audOut.params["gain"] = 0.86f;

        NodeGraphNode ribbon = makeNode(3, "pattern", 470.0f, 360.0f);
        ribbon.params["mode"] = "spiral";
        ribbon.params["color"] = "#80FFD2";
        ribbon.params["background"] = "#05070B";
        ribbon.params["backdrop_opacity"] = 1.0f;
        ribbon.params["count"] = 28.0f;
        ribbon.params["thickness"] = 0.035f;
        ribbon.params["speed"] = 0.12f;

        NodeGraphNode out = makeNode(4, "output", 820.0f, 360.0f);

        graph.nodes = {bass, audOut, ribbon, out};
        graph.cables = {
            NodeGraphCable{1, "audio", 2, "in"},
            NodeGraphCable{1, "mod", 3, "thickness"},
            NodeGraphCable{1, "mod", 3, "angle"},
            NodeGraphCable{3, "out", 4, "in"},
        };
        graph.setExposed(1, "genre", true);
        graph.setExposed(1, "sidechain", true);
        graph.setExposed(1, "tone", true);
        graph.setExposed(1, "drive", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "particle_sparks") {
        // Points Generator -> Particle Simulate -> Orbit Camera -> Particle Render -> Output
        // Optional helper branch per preset: Gradient ramp, Timer -> Math/Vector modulation,
        // or Pattern texture -> Points Generator (PointCloudFromTexture sampling).
        NodeGraphNode pts = makeNode(1, "points_generator", 40.0f, 90.0f);
        NodeGraphNode sim = makeNode(2, "particle_simulate", 300.0f, 90.0f);
        NodeGraphNode cam = makeNode(3, "orbit_camera", 560.0f, 90.0f);
        NodeGraphNode render = makeNode(4, "particle_render", 820.0f, 90.0f);
        NodeGraphNode out = makeNode(5, "output", 1100.0f, 90.0f);

        // Shared default: golden Sparks.
        pts.params["shape"] = "sphere";
        pts.params["count"] = 1500.0f;
        pts.params["radius"] = 1.35f;
        pts.params["spread"] = 0.55f;
        pts.params["size"] = 1.0f;
        pts.params["seed"] = 7.0f;
        pts.params["color_a"] = "#FFE7A0";
        pts.params["color_b"] = "#FF7A1A";
        sim.params["lifetime"] = 4.5f;
        sim.params["speed"] = 0.72f;
        sim.params["spread"] = 0.68f;
        sim.params["gravity"] = 0.18f;
        sim.params["turbulence"] = 0.8f;
        sim.params["turb_scale"] = 0.72f;
        sim.params["air_resistance"] = 0.34f;
        sim.params["swirl"] = 0.9f;
        sim.params["time_scale"] = 1.0f;
        sim.params["seed"] = 7.0f;
        sim.params["size"] = 1.0f;
        cam.params["yaw"] = 26.0f;
        cam.params["pitch"] = 16.0f;
        cam.params["distance"] = 4.9f;
        cam.params["fov"] = 55.0f;
        cam.params["zoom"] = 1.0f;
        cam.params["auto_orbit"] = 16.0f;
        render.params["size"] = 4.6f;
        render.params["opacity"] = 1.0f;
        render.params["glow"] = 0.78f;
        render.params["depth_fade"] = 0.65f;
        render.params["size_over_life"] = -0.38f;
        render.params["lifetime_fade"] = 0.72f;
        render.params["background_opacity"] = 1.0f;
        render.params["background"] = "#030509";
        render.params["color_a"] = "#FFF3B8";
        render.params["color_b"] = "#FF9A1F";
        render.params["color_c"] = "#FF2D3A";

        graph.cables = {
            NodeGraphCable{1, "out", 2, "in"},
            NodeGraphCable{2, "out", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
        };

        if (presetId == "galaxy-swarm") {
            pts.params["shape"] = "sphere_volume";
            pts.params["count"] = 1800.0f;
            pts.params["radius"] = 1.55f;
            pts.params["spread"] = 0.8f;
            pts.params["seed"] = 19.0f;
            sim.params["lifetime"] = 6.0f;
            sim.params["speed"] = 0.42f;
            sim.params["spread"] = 0.48f;
            sim.params["gravity"] = 0.02f;
            sim.params["turbulence"] = 0.9f;
            sim.params["turb_scale"] = 0.55f;
            sim.params["air_resistance"] = 0.16f;
            sim.params["swirl"] = 1.35f;
            sim.params["time_scale"] = 0.85f;
            cam.params["yaw"] = 34.0f;
            cam.params["pitch"] = 24.0f;
            cam.params["distance"] = 5.0f;
            cam.params["fov"] = 52.0f;
            cam.params["auto_orbit"] = 12.0f;
            render.params["size"] = 3.9f;
            render.params["glow"] = 0.88f;
            render.params["depth_fade"] = 0.8f;
            render.params["size_over_life"] = -0.22f;
            render.params["lifetime_fade"] = 0.8f;
            render.params["background"] = "#02030A";

            NodeGraphNode ramp = makeNode(6, "gradient", 820.0f, 360.0f);
            ramp.params["angle"] = 0.0f;
            ramp.params["color_a"] = "#7DF9FF";
            ramp.params["color_b"] = "#8A3DFF";
            graph.nodes = {pts, sim, cam, render, out, ramp};
            graph.cables.push_back(NodeGraphCable{6, "out", 4, "gradient"});
        } else if (presetId == "ember-vortex") {
            pts.params["shape"] = "helix";
            pts.params["count"] = 1800.0f;
            pts.params["radius"] = 1.05f;
            pts.params["spread"] = 0.7f;
            pts.params["seed"] = 13.0f;
            pts.params["color_a"] = "#FFE08A";
            pts.params["color_b"] = "#FF3B1F";
            sim.params["lifetime"] = 3.6f;
            sim.params["speed"] = 1.15f;
            sim.params["spread"] = 0.35f;
            sim.params["gravity"] = 0.28f;
            sim.params["turbulence"] = 1.35f;
            sim.params["turb_scale"] = 0.65f;
            sim.params["air_resistance"] = 0.5f;
            sim.params["swirl"] = 2.3f;
            sim.params["time_scale"] = 1.1f;
            sim.params["seed"] = 13.0f;
            cam.params["yaw"] = 15.0f;
            cam.params["pitch"] = 8.0f;
            cam.params["distance"] = 4.9f;
            cam.params["fov"] = 58.0f;
            cam.params["auto_orbit"] = 22.0f;
            render.params["size"] = 4.2f;
            render.params["glow"] = 0.7f;
            render.params["depth_fade"] = 0.7f;
            render.params["size_over_life"] = -0.5f;
            render.params["lifetime_fade"] = 0.8f;
            render.params["background"] = "#050202";
            render.params["color_a"] = "#FFF2B0";
            render.params["color_b"] = "#FF7A18";
            render.params["color_c"] = "#B3001B";
            graph.nodes = {pts, sim, cam, render, out};
        } else if (presetId == "pulsing-sparks") {
            // Timer (radians/s) -> Math/Vector (sin + bias 1) -> Particle Render opacity.
            render.params["opacity"] = 0.45f;
            NodeGraphNode timer = makeNode(6, "timer", 40.0f, 360.0f);
            timer.params["mode"] = "seconds";
            timer.params["speed"] = 3.0f;
            timer.params["offset"] = 0.0f;
            timer.params["length"] = 4.0f;
            NodeGraphNode math = makeNode(7, "math_op", 300.0f, 360.0f);
            math.params["op"] = "sin";
            math.params["a"] = 0.0f;
            math.params["b"] = 1.0f;
            math.params["scale"] = 1.0f;
            math.params["bias"] = 1.0f;
            graph.nodes = {pts, sim, cam, render, out, timer, math};
            graph.cables.push_back(NodeGraphCable{6, "out", 7, "a"});
            graph.cables.push_back(NodeGraphCable{7, "out", 4, "opacity"});
        } else if (presetId == "texture-pointcloud") {
            // Pattern rings -> Points Generator `texture` (PointCloudFromTexture sampling).
            pts.params["shape"] = "texture";
            pts.params["count"] = 2200.0f;
            pts.params["radius"] = 1.45f;
            pts.params["spread"] = 0.45f;
            pts.params["seed"] = 5.0f;
            pts.x = 320.0f;
            sim.x = 580.0f;
            cam.x = 840.0f;
            render.x = 1100.0f;
            out.x = 1380.0f;
            sim.params["lifetime"] = 5.5f;
            sim.params["speed"] = 0.55f;
            sim.params["spread"] = 0.4f;
            sim.params["gravity"] = 0.06f;
            sim.params["turbulence"] = 0.95f;
            sim.params["turb_scale"] = 0.8f;
            sim.params["air_resistance"] = 0.3f;
            sim.params["swirl"] = 1.2f;
            cam.params["auto_orbit"] = 18.0f;
            render.params["size"] = 4.0f;
            render.params["glow"] = 0.8f;
            render.params["background"] = "#020608";
            render.params["color_a"] = "#EAFFF9";
            render.params["color_b"] = "#2EE59D";
            render.params["color_c"] = "#1C6BFF";

            NodeGraphNode rings = makeNode(6, "pattern", 40.0f, 320.0f);
            rings.params["mode"] = "rings";
            rings.params["color"] = "#80FFD2";
            rings.params["count"] = 12.0f;
            rings.params["thickness"] = 0.055f;
            rings.params["spacing"] = 0.05f;
            rings.params["angle"] = 0.0f;
            rings.params["speed"] = 0.0f;
            rings.params["backdrop_opacity"] = 0.0f;
            rings.params["background"] = "#000000";
            graph.nodes = {pts, sim, cam, render, out, rings};
            graph.cables.push_back(NodeGraphCable{6, "out", 1, "texture"});
        } else {
            // sparks-gold (default)
            graph.nodes = {pts, sim, cam, render, out};
        }

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    if (family.id == "arp_superformula") {
        // M185 Sequencer (Berlin Arp) -> Chorder (Seventh) -> Arpeggiator -> Wavetable Synth -> Multitap Delay -> Audio Out
        // + L-System Superformula -> Output
        NodeGraphNode m185 = makeNode(1, "m185_sequencer", 60.0f, 60.0f);
        m185.params["preset"] = "berlin_arp";
        m185.params["interval"] = "8n";
        m185.params["octave"] = 4.0f;

        NodeGraphNode chd = makeNode(2, "chorder", 380.0f, 60.0f);
        chd.params["chord_type"] = "seventh";
        chd.params["scale"] = "dorian";

        NodeGraphNode arp = makeNode(3, "arpeggiator", 640.0f, 60.0f);
        arp.params["mode"] = "up_down";
        arp.params["interval"] = "16n";
        arp.params["octaves"] = 2.0f;

        NodeGraphNode wt = makeNode(4, "wavetable", 900.0f, 60.0f);
        wt.params["table"] = "harmonic_organ";
        wt.params["cutoff"] = 3600.0f;

        NodeGraphNode dly = makeNode(5, "multitap_delay", 1160.0f, 60.0f);
        dly.params["wet"] = 0.45f;
        dly.params["spread"] = 0.80f;

        NodeGraphNode audOut = makeNode(6, "audio_output", 1420.0f, 60.0f);
        audOut.params["gain"] = 0.85f;

        NodeGraphNode lsys = makeNode(7, "lsystem", 400.0f, 320.0f);
        lsys.params = familyPresetParams(family, presetId);

        NodeGraphNode out = makeNode(8, "output", 720.0f, 320.0f);

        graph.nodes = {m185, chd, arp, wt, dly, audOut, lsys, out};
        graph.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "midi", 3, "in"},
            NodeGraphCable{3, "midi", 4, "in"},
            NodeGraphCable{3, "mod", 4, "pos_mod"},
            NodeGraphCable{4, "out", 5, "in"},
            NodeGraphCable{5, "out", 6, "in"},
            NodeGraphCable{4, "env", 7, "growth"},
            NodeGraphCable{3, "mod", 7, "angle"},
            NodeGraphCable{7, "out", 8, "in"},
        };
        graph.setExposed(1, "scale", true);
        graph.setExposed(3, "mode", true);
        graph.setExposed(4, "wave_pos", true);
        graph.setExposed(5, "wet", true);
        graph.setExposed(7, "mode", true);

        return json{{"graph", graph.toJson()},
                    {"width", width},
                    {"height", height},
                    {"bpm", bpm},
                    {"speed_percent", 100}};
    }

    NodeGraphNode generator;
    generator.id = 1;
    generator.type = family.generator;
    generator.x = 80.0f;
    generator.y = 80.0f;
    generator.params = familyPresetParams(family, presetId);
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    output.x = 460.0f;
    output.y = 120.0f;
    graph.nodes = {generator, output};
    graph.cables.push_back(NodeGraphCable{1, "out", 2, "in"});
    if (family.section == "video") {
        // Video Source category: expose every generator parameter in the Clip Panel so
        // the experience after dropping/picking a source matches the full source controls.
        if (const NodeTypeSpec* generatorSpec = findNodeType(generator.type)) {
            for (const NodeParamSpec& param : generatorSpec->params)
                graph.setExposed(1, param.key, true);
        }
    }
    return json{{"graph", graph.toJson()},
                {"width", width},
                {"height", height},
                {"bpm", bpm},
                {"speed_percent", 100}};
}

std::string familyClipName(const SourceFamily& family, const std::string& presetId) {
    for (const SourceFamilyPreset& entry : family.presets)
        if (entry.id == presetId) return entry.name;
    return family.name;
}

bool captureUserPreset(const Clip& clip, UserSourcePreset& out, std::string* error) {
    if (error) error->clear();
    const std::string id = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    if (type == "isf") {
        if (error) *error = "ISF clips keep their own export";
        return false;
    }

    const json settings = settingsOf(clip);
    out = UserSourcePreset{};
    out.name = clip.name.empty() ? "Preset" : clip.name;

    if (id == "rona_nodes") {
        if (!settings.contains("graph")) {
            if (error) *error = "The node graph is empty";
            return false;
        }
        out.engine = "nodes";
        json payload{{"graph", settings["graph"]}};
        copyIfPresent(settings, payload, "width");
        copyIfPresent(settings, payload, "height");
        copyIfPresent(settings, payload, "output_format");
        copyIfPresent(settings, payload, "speed_percent");
        out.source = json{{"id", "rona_nodes"}, {"type", "obs"}, {"settings", payload}};
    } else if (id == "browser_source" && settings.value("mode", std::string("url")) == "code") {
        if (!settings.contains("code") || !settings["code"].is_object()) {
            if (error) *error = "The code page is empty";
            return false;
        }
        out.engine = "website";
        json payload{{"mode", "code"},
                     {"code", settings["code"]},
                     {"local_file", false},
                     {"url", ""},
                     {"code_token", ""},
                     {"code_version", 1}};
        copyIfPresent(settings, payload, "width");
        copyIfPresent(settings, payload, "height");
        copyIfPresent(settings, payload, "fps");
        copyIfPresent(settings, payload, "fps_custom");
        copyIfPresent(settings, payload, "restart_when_active");
        copyIfPresent(settings, payload, "shutdown_when_not_visible");
        out.source = json{{"id", "browser_source"}, {"type", "obs"}, {"settings", payload}};
    } else {
        if (error) *error = "Only inline Website pages and Nodes clips can be saved";
        return false;
    }

    if (out.key.empty()) out.key = newKey();
    return true;
}

bool instantiateUserPreset(const UserSourcePreset& preset, json& source, std::string* error) {
    if (error) error->clear();
    if (!preset.source.is_object()) {
        if (error) *error = "preset has no source";
        return false;
    }
    source = preset.source;
    const std::string id = source.value("id", std::string());
    if (!source.contains("settings") || !source["settings"].is_object())
        source["settings"] = json::object();
    json& settings = source["settings"];
    if (id == "browser_source") {
        if (settings.value("mode", std::string("url")) != "code" ||
            !settings.contains("code") || !settings["code"].is_object()) {
            if (error) *error = "preset page has no code";
            return false;
        }
        // Fresh page per clip: a token/URL from another session would point at a page the
        // server does not know.
        settings["url"] = "";
        settings["local_file"] = false;
        settings["code_token"] = "";
        settings["code_version"] = 1;
    } else if (id == "rona_nodes") {
        if (!settings.contains("graph")) {
            if (error) *error = "preset graph is missing";
            return false;
        }
    } else {
        if (error) *error = "preset source is not supported";
        return false;
    }
    return true;
}

std::vector<UserSourcePreset> loadUserPresets(const std::string& directory) {
    std::vector<UserSourcePreset> presets;
    if (directory.empty()) return presets;
    std::error_code code;
    std::filesystem::directory_iterator it(directory, code);
    if (code) return presets;
    for (const auto& entry : it) {
        if (!entry.is_regular_file(code) || code) continue;
        if (lowered(entry.path().extension().string()) != ".json") continue;
        UserSourcePreset preset;
        if (!readPresetFile(entry.path(), preset)) continue;
        presets.push_back(std::move(preset));
    }
    std::sort(presets.begin(), presets.end(),
              [](const UserSourcePreset& a, const UserSourcePreset& b) {
                  return lowered(a.name) < lowered(b.name);
              });
    return presets;
}

bool saveUserPreset(const std::string& directory, const UserSourcePreset& preset,
                    std::string* error) {
    if (error) error->clear();
    if (directory.empty() || preset.key.empty()) {
        if (error) *error = "preset has no key";
        return false;
    }
    std::error_code code;
    std::filesystem::create_directories(directory, code);
    if (code) {
        if (error) *error = code.message();
        return false;
    }

    // Saving under a new name replaces the old file instead of leaving a second copy.
    std::filesystem::directory_iterator it(directory, code);
    if (!code) {
        for (const auto& entry : it) {
            if (!entry.is_regular_file(code) || code) continue;
            UserSourcePreset existing;
            if (!readPresetFile(entry.path(), existing)) continue;
            if (existing.key != preset.key) continue;
            std::filesystem::remove(entry.path(), code);
            break;
        }
    }

    const json document{
        {"format", "rona-source-preset"},
        {"formatVersion", 1},
        {"key", preset.key},
        {"name", preset.name},
        {"engine", preset.engine},
        {"createdBy", json{{"app", "rona"}, {"version", "0.1.0"}}},
        {"source", preset.source},
    };
    const std::filesystem::path path = presetPath(directory, preset);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    file << document.dump(2) << "\n";
    if (!file) {
        if (error) *error = "cannot write " + path.string();
        return false;
    }
    return true;
}

bool deleteUserPreset(const std::string& directory, const std::string& key) {
    if (directory.empty() || key.empty()) return false;
    std::error_code code;
    std::filesystem::directory_iterator it(directory, code);
    if (code) return false;
    for (const auto& entry : it) {
        if (!entry.is_regular_file(code) || code) continue;
        UserSourcePreset preset;
        if (!readPresetFile(entry.path(), preset)) continue;
        if (preset.key != key) continue;
        return std::filesystem::remove(entry.path(), code) && !code;
    }
    return false;
}

} // namespace rona::core
