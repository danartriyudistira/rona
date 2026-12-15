#include "core/source_catalog.h"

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

        SourceFamily solid;
        solid.id = "solid";
        solid.name = "Solid Color";
        solid.section = "video";
        solid.engine = "nodes";
        solid.generator = "solid";
        solid.defaults = color("#0E1012");
        solid.presets = {
            preset("mint", "Mint", color("#80FFD2")),
            preset("white", "White", color("#FFFFFF")),
            preset("pink", "Neon Pink", color("#FF4FA3")),
        };
        out.push_back(solid);

        SourceFamily gradient;
        gradient.id = "gradient";
        gradient.name = "Gradient";
        gradient.section = "video";
        gradient.engine = "nodes";
        gradient.generator = "gradient";
        gradient.defaults = json{{"angle", 0.0f},
                                 {"color_a", "#101314"},
                                 {"color_b", "#80FFD2"}};
        gradient.presets = {
            preset("mint-fade", "Mint Fade", json{{"angle", 0.0f}}),
            preset("sunset", "Sunset",
                   json{{"angle", 120.0f}, {"color_a", "#FF6B35"}, {"color_b", "#7A1FA2"}}),
            preset("ice", "Ice",
                   json{{"angle", 45.0f}, {"color_a", "#0A1A2F"}, {"color_b", "#6EC6FF"}}),
        };
        out.push_back(gradient);

        SourceFamily checker;
        checker.id = "checker";
        checker.name = "Checker";
        checker.section = "video";
        checker.engine = "nodes";
        checker.generator = "checker";
        checker.defaults = json{{"color_a", "#0E1012"},
                                {"color_b", "#80FFD2"},
                                {"cells", 8.0f},
                                {"offset", 0.0f},
                                {"speed", 0.0f}};
        checker.presets = {
            preset("fine", "Fine", json{{"cells", 24.0f}, {"color_b", "#3E5A55"}}),
            preset("bold", "Bold", json{{"cells", 4.0f}}),
            preset("scroll", "Scroll",
                   json{{"cells", 10.0f}, {"speed", 0.25f}, {"color_b", "#6EC6FF"}}),
        };
        out.push_back(checker);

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
                             {"font", "Segoe UI"},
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
        drumVisual.section = "video";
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
    if (type == "cables" || type == "isf") {
        if (error) *error = "Cables and ISF clips keep their own export";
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
