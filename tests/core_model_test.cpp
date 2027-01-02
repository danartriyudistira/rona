#include <catch_amalgamated.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <cstdlib>
#include <utility>
#include <vector>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "rona/domain/gain.h"
#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"
#include "rona/domain/model.h"
#include "rona/domain/undo_snapshot.h"
#include "rona/domain/platform_sources.h"
#include "rona/project/code_document.h"
#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/midi/midi_clip_tools.h"
#include "nodes/modules/midi/midi_macro.h"
#include "nodes/modules/midi/midi_fx.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "nodes/modules/midi/midi_file.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/visual/source/pop_pattern.h"
#include "nodes/modules/visual/source/sticker_cutout.h"
#include "nodes/modules/visual/source/collage_patchwork.h"
#include "nodes/modules/visual/source/diagram_hud.h"
#include "nodes/modules/utility/utility_control.h"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include "rona/domain/playback.h"
#include "rona/project/project.h"
#include "rona/domain/resolume_osc.h"
#include "extensions/source/source_catalog.h"
#include "extensions/source/source_size.h"
#include "extensions/effect/effect_catalog.h"
#include "rona/domain/transform.h"
#include "rona/domain/tempo.h"
#include "media/audio_analysis.h"
#include "media/audio_cache.h"
#include "media/audio_fft.h"
#include "media/audio_peaks.h"
#include "media/audio_warp.h"
#include "rona/engine/mix_state.h"

using namespace rona::core;

// Catch2's amalgamated main() creates no Qt application, but several cases paint text
// with QPainter/QFontDatabase. On macOS the CoreText font engine aborts unless a
// QGuiApplication exists. Create one for the whole binary before main(); the add-on
// tests' own QCoreApplication helper then reuses this instance instead of creating a
// second one. Offscreen keeps the suite headless. Other platforms keep their upstream
// behaviour (their CI already passes with the QCoreApplication helper).
#if defined(__APPLE__)
namespace {
struct GlobalTestGuiApplication {
    int argc = 1;
    char* argv[2] = {const_cast<char*>("rona-tests"), nullptr};
    QGuiApplication* app = nullptr;
    GlobalTestGuiApplication() {
        if (QCoreApplication::instance() != nullptr) return;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = new QGuiApplication(argc, argv);
    }
};
static GlobalTestGuiApplication s_globalTestGuiApplication;
} // namespace
#endif

TEST_CASE("undo snapshot shares unchanged clips and materializes edits") {
    Composition comp = Composition::create_default();
    while (comp.layers.size() < 2) comp.layers.push_back(Layer{});
    while (comp.columns.size() < 4) comp.columns.push_back(Column{"Column"});
    for (Layer& layer : comp.layers) layer.clips.assign(comp.columns.size(), std::nullopt);

    Clip clipA;
    clipA.id = 1;
    clipA.name = "Clip A";
    clipA.source = json{{"type", "obs"},
                        {"id", "ffmpeg_source"},
                        {"settings", {{"local_file", "C:/media/clip.mp4"}}}};
    clipA.media_secs = 12.0;
    clipA.midi_clip.notes.push_back({60, 0.0, 0.25, 0.8f, 1.0f});
    ensureClipGraph(clipA);
    Clip clipB = clipA;
    clipB.id = 2;
    clipB.name = "Clip B";
    comp.layers[0].clips[0] = clipA;
    comp.layers[0].clips[1] = clipB;

    comp.decks.clear();
    Deck deck;
    deck.name = "Deck 1";
    deck.columns = comp.columns;
    deck.clips.assign(comp.layers.size(),
                      std::vector<std::optional<Clip>>(comp.columns.size()));
    deck.clips[0][0] = clipA;
    comp.decks.push_back(deck);

    UndoSnapshot s0 = UndoSnapshot::capture(comp);
    REQUIRE(s0.clipCount() == 3);
    CHECK(s0.materialize() == comp);
    CHECK(s0.metadataBytes() > 0);
    CHECK(estimateClipBytes(*s0.layerClips[0][0]) > sizeof(Clip));

    // Unchanged snapshot capture reuses every clip pointer.
    UndoSnapshot same = UndoSnapshot::capture(comp, &s0);
    CHECK(same.equals(s0));
    CHECK(same.layerClips[0][0].get() == s0.layerClips[0][0].get());
    CHECK(same.deckClips[0][0][0].get() == s0.deckClips[0][0][0].get());

    // Editing one clip copies only that clip; the other slot stays shared.
    comp.layers[0].clips[0]->name = "Clip A Edited";
    UndoSnapshot s1 = UndoSnapshot::capture(comp, &s0);
    CHECK_FALSE(s1.equals(s0));
    CHECK(s1.sameStructure(s0));
    CHECK(s1.layerClips[0][0].get() != s0.layerClips[0][0].get());
    CHECK(s1.layerClips[0][1].get() == s0.layerClips[0][1].get());
    CHECK(s1.deckClips[0][0][0].get() == s0.deckClips[0][0][0].get());
    CHECK(s0.materialize().layers[0].clips[0]->name == "Clip A");
    CHECK(s1.materialize().layers[0].clips[0]->name == "Clip A Edited");

    // Internally probed media duration is absorbed without creating a new edit.
    comp.layers[0].clips[1]->media_secs = 42.0;
    UndoSnapshot s2 = UndoSnapshot::capture(comp, &s1);
    CHECK_FALSE(s2.equals(s1));
    CHECK(s2.absorbMediaSecs(2, 42.0));
    CHECK(s2.materialize().layers[0].clips[1]->media_secs == Catch::Approx(42.0));

    // Removing a clip is a structural change.
    comp.layers[0].clips[0].reset();
    UndoSnapshot s3 = UndoSnapshot::capture(comp, &s2);
    CHECK_FALSE(s3.sameStructure(s2));
    CHECK(s3.clipCount() == 2);
    CHECK_FALSE(s3.equals(s2));
}

TEST_CASE("beat clock advances at the tempo") {
    BeatClock clock;
    clock.set_bpm(120.0f);
    clock.advance(1.0);
    REQUIRE(clock.beat() == Catch::Approx(2.0));
    clock.advance(0.5);
    REQUIRE(clock.beat() == Catch::Approx(3.0));
    clock.set_bpm(60.0f);
    clock.advance(1.0);
    REQUIRE(clock.beat() == Catch::Approx(4.0));
}

TEST_CASE("tap tempo converges on steady taps") {
    BeatClock clock;
    REQUIRE(clock.tap(0.0) == Catch::Approx(120.0f));
    REQUIRE(clock.tap(0.5) == Catch::Approx(120.0f));
    REQUIRE(clock.tap(1.0) == Catch::Approx(120.0f));
    clock.tap(1.5);
    clock.tap(2.0);
    REQUIRE(clock.bpm() > 110.0f);
    REQUIRE(clock.bpm() < 130.0f);
}

TEST_CASE("bpm is clamped to a usable range") {
    BeatClock clock;
    clock.set_bpm(5.0f);
    REQUIRE(clock.bpm() == Catch::Approx(20.0f));
    clock.set_bpm(1000.0f);
    REQUIRE(clock.bpm() == Catch::Approx(300.0f));
}

TEST_CASE("launch quantise snaps to the next boundary") {
    REQUIRE(next_launch_beat(10.4, LaunchQuantise::Off) == Catch::Approx(10.4));
    REQUIRE(next_launch_beat(10.4, LaunchQuantise::Beat) == Catch::Approx(11.0));
    REQUIRE(next_launch_beat(10.0, LaunchQuantise::Beat) == Catch::Approx(11.0));
    REQUIRE(next_launch_beat(10.4, LaunchQuantise::Bar) == Catch::Approx(12.0));
    REQUIRE(next_launch_beat(12.0, LaunchQuantise::Bar) == Catch::Approx(16.0));
    REQUIRE(next_launch_beat(3.0, LaunchQuantise::Bar, 3.0) == Catch::Approx(6.0));
}

TEST_CASE("project save/load round-trips composition and media") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-project-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const fs::path media = dir / "clip.mov";
    {
        std::ofstream file(media, std::ios::binary);
        file << "fake video bytes";
    }
    const fs::path project = dir / "test.rona";

    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 42;
    clip.name = "Clip A";
    clip.source = json{{"type", "video"}, {"path", media.string()}};
    clip.speed = 1.5f;
    clip.sync_beats = 4.0f;
    clip.beat_snap = 3;
    clip.ignore_column = true;
    clip.opacity = 0.5f;
    clip.width = 640;
    clip.height = 360;
    clip.blend = BlendMode::Add;
    clip.transition_secs = 0.75f;
    clip.transition_blend = BlendMode::Screen;
    comp.layers[0].clips[0] = clip;

    const auto saved = saveProject(project.string(), comp);
    REQUIRE(saved.ok);
    REQUIRE(fs::exists(project));

    Composition loaded;
    const auto result = loadProject(project.string(), loaded);
    REQUIRE(result.ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    REQUIRE(loaded.layers[0].clips[0]->id == 42);
    REQUIRE(loaded.layers[0].clips[0]->name == "Clip A");
    REQUIRE(loaded.layers[0].clips[0]->speed == Catch::Approx(1.5f));
    REQUIRE(loaded.layers[0].clips[0]->sync_beats == Catch::Approx(4.0f));
    REQUIRE(loaded.layers[0].clips[0]->beat_snap == 3);
    REQUIRE(loaded.layers[0].clips[0]->ignore_column);
    REQUIRE(loaded.layers[0].clips[0]->opacity == Catch::Approx(0.5f));
    REQUIRE(loaded.layers[0].clips[0]->width == 640);
    REQUIRE(loaded.layers[0].clips[0]->height == 360);
    REQUIRE(loaded.layers[0].clips[0]->blend == BlendMode::Add);
    REQUIRE(loaded.layers[0].clips[0]->transition_secs == Catch::Approx(0.75f));
    REQUIRE(loaded.layers[0].clips[0]->transition_blend == BlendMode::Screen);

    // Legacy `{type:"video", path}` is migrated to the OBS-backed schema on load, and
    // the packaged media path is rewritten into settings.local_file.
    REQUIRE(loaded.layers[0].clips[0]->source.value("type", std::string()) == "obs");
    REQUIRE(loaded.layers[0].clips[0]->source.value("id", std::string()) == "ffmpeg_source");
    const std::string restored = loaded.layers[0].clips[0]->source.at("settings")
                                     .at("local_file")
                                     .get<std::string>();
    REQUIRE(fs::exists(restored));

    fs::remove_all(dir, ec);
}

TEST_CASE("project packages glTF and image node assets and rewrites their paths") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-node-asset-pack-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const fs::path glb = dir / "model-source.glb";
    const fs::path png = dir / "badge-source.png";
    {
        std::ofstream file(glb, std::ios::binary);
        file << "glTF-bytes";
        std::ofstream image(png, std::ios::binary);
        image << "png-bytes";
    }
    const fs::path project = dir / "assets.rona";

    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 1;
    clip.name = "3D + Image";
    NodeGraph graph;
    NodeGraphNode gltf;
    gltf.id = 1;
    gltf.type = "gltf_mesh";
    gltf.params = defaultParams(*findNodeType("gltf_mesh"));
    gltf.params["path"] = glb.string();
    NodeGraphNode image;
    image.id = 2;
    image.type = "image";
    image.data = json{{"path", png.string()}};
    NodeGraphNode out;
    out.id = 3;
    out.type = "output";
    graph.nodes = {gltf, image, out};
    clip.source = json{{"id", "rona_nodes"},
                       {"type", "obs"},
                       {"settings", json{{"graph", graph.toJson()}}}};
    comp.layers[0].clips[0] = clip;
    REQUIRE(saveProject(project.string(), comp).ok);

    Composition loaded;
    REQUIRE(loadProject(project.string(), loaded).ok);
    const json& loadedGraph =
        loaded.layers[0].clips[0]->source.at("settings").at("graph");
    NodeGraph parsed = NodeGraph::fromJson(loadedGraph);
    const NodeGraphNode* loadedGltf = parsed.findNode(1);
    const NodeGraphNode* loadedImage = parsed.findNode(2);
    REQUIRE(loadedGltf != nullptr);
    REQUIRE(loadedImage != nullptr);
    const std::string loadedGlbPath = loadedGltf->params.value("path", std::string());
    const std::string loadedPngPath = loadedImage->data.value("path", std::string());
    REQUIRE(fs::exists(loadedGlbPath));
    REQUIRE(fs::exists(loadedPngPath));
    REQUIRE(fs::path(loadedGlbPath).filename() == "model-source.glb");
    REQUIRE(fs::path(loadedPngPath).filename() == "badge-source.png");

    fs::remove_all(dir, ec);
}

TEST_CASE("clip thumbnails round-trip inside the project package") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-thumb-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const fs::path project = dir / "thumbs.rona";
    auto comp = Composition::create_default();
    comp.layers[0].clips[0] = Clip{};
    comp.layers[0].clips[0]->id = 7;

    ThumbnailMap thumbs;
    thumbs[7] = {0x89, 0x50, 0x4E, 0x47, 1, 2, 3};
    thumbs[99] = {0x89, 0x50, 0x4E, 0x47, 9};

    REQUIRE(saveProject(project.string(), comp, &thumbs).ok);

    Composition loaded;
    ThumbnailMap restored;
    REQUIRE(loadProject(project.string(), loaded, &restored).ok);
    REQUIRE(restored.size() == 2);
    REQUIRE(restored[7] == thumbs[7]);
    REQUIRE(restored[99] == thumbs[99]);

    // Without the optional map the project still opens and no thumbnails leak in.
    Composition plain;
    REQUIRE(loadProject(project.string(), plain).ok);
    REQUIRE(plain.layers[0].clips[0]->id == 7);

    fs::remove_all(dir, ec);
}

TEST_CASE("project media defaults to reference with pack, unpack and cleanup") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-media-storage-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path mediaA = dir / "clip-a.bin";
    const fs::path mediaB = dir / "clip-b.bin";
    {
        std::ofstream a(mediaA, std::ios::binary);
        a << std::string(4096, 'A');
        std::ofstream b(mediaB, std::ios::binary);
        b << std::string(2048, 'B');
    }

    auto comp = Composition::create_default();
    Clip clipA;
    clipA.id = 1;
    clipA.name = "A";
    clipA.source = json{{"type", "obs"},
                        {"id", "ffmpeg_source"},
                        {"settings", {{"local_file", mediaA.string()}}}};
    Clip clipB = clipA;
    clipB.id = 2;
    clipB.name = "B";
    clipB.source["settings"]["local_file"] = mediaB.string();
    comp.layers[0].clips[0] = clipA;
    comp.layers[0].clips[1] = clipB;

    const fs::path project = dir / "media.rona";
    ProjectMediaInfo refMedia;
    REQUIRE(saveProject(project.string(), comp, nullptr, nullptr, nullptr, &refMedia).ok);
    REQUIRE(refMedia.resources.size() == 2);
    REQUIRE_FALSE(refMedia.resources[0].packed);

    std::vector<ProjectArchiveEntry> entries;
    REQUIRE(listProjectArchive(project.string(), entries));
    for (const ProjectArchiveEntry& entry : entries)
        REQUIRE(entry.name.rfind("visuals/media/", 0) != 0);

    Composition loadedRef;
    ProjectMediaInfo loadedRefMedia;
    REQUIRE(loadProject(project.string(), loadedRef, nullptr, &loadedRefMedia).ok);
    REQUIRE(loadedRef.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>() ==
            mediaA.string());
    REQUIRE_FALSE(loadedRefMedia.resources[0].packed);

    // Pack All embeds the referenced files; originals can then be deleted.
    ProjectSaveOptions packAll;
    packAll.autoPack = true;
    ProjectMediaInfo packedMedia;
    REQUIRE(saveProject(project.string(), comp, nullptr, &packAll, nullptr, &packedMedia).ok);
    REQUIRE(packedMedia.resources.size() == 2);
    REQUIRE(packedMedia.resources[0].packed);
    entries.clear();
    REQUIRE(listProjectArchive(project.string(), entries));
    int mediaEntries = 0;
    for (const ProjectArchiveEntry& entry : entries)
        if (entry.name.rfind("visuals/media/", 0) == 0) ++mediaEntries;
    REQUIRE(mediaEntries == 2);

    fs::remove(mediaA);
    fs::remove(mediaB);
    // Saving again after originals are gone reuses the packed bytes in the archive.
    ProjectMediaInfo repackedMedia;
    REQUIRE(saveProject(project.string(), comp, nullptr, nullptr, &packedMedia, &repackedMedia)
                .ok);
    REQUIRE(repackedMedia.resources.size() == 2);
    REQUIRE(repackedMedia.resources[0].packed);
    Composition loadedPacked;
    ProjectMediaInfo loadedPackedMedia;
    REQUIRE(loadProject(project.string(), loadedPacked, nullptr, &loadedPackedMedia).ok);
    REQUIRE(loadedPackedMedia.resources.size() == 2);
    REQUIRE(loadedPackedMedia.resources[0].packed);
    const std::string extractedA =
        loadedPacked.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>();
    REQUIRE(fs::exists(extractedA));
    REQUIRE(fs::file_size(extractedA) == 4096);
    REQUIRE(fs::path(extractedA).filename() == "clip-a.bin");

    // Simulate Unpack: copy packed payloads out, rewrite paths, save as reference again.
    const fs::path unpackedDir = dir / "unpacked";
    fs::create_directories(unpackedDir, ec);
    std::map<std::string, std::string> mapping;
    for (MediaResourceInfo& res : loadedPackedMedia.resources) {
        const fs::path dest = unpackedDir / fs::path(res.originalPath).filename();
        fs::copy_file(res.resolvedPath, dest, fs::copy_options::overwrite_existing, ec);
        REQUIRE_FALSE(ec);
        mapping[res.resolvedPath] = dest.string();
        res.originalPath = dest.string();
        res.resolvedPath = dest.string();
        res.packed = false;
        res.packedEntry.clear();
        res.missing = false;
    }
    rewriteCompositionMediaPaths(loadedPacked, mapping);
    ProjectMediaInfo unpackedMedia;
    REQUIRE(saveProject(project.string(), loadedPacked, nullptr, nullptr, &loadedPackedMedia,
                        &unpackedMedia)
                .ok);
    REQUIRE_FALSE(unpackedMedia.resources[0].packed);
    entries.clear();
    REQUIRE(listProjectArchive(project.string(), entries));
    for (const ProjectArchiveEntry& entry : entries)
        REQUIRE(entry.name.rfind("visuals/media/", 0) != 0);

    Composition reloaded;
    ProjectMediaInfo reloadedMedia;
    REQUIRE(loadProject(project.string(), reloaded, nullptr, &reloadedMedia).ok);
    REQUIRE(reloaded.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>() ==
            (unpackedDir / "clip-a.bin").string());
    REQUIRE(fs::exists(unpackedDir / "clip-a.bin"));
    REQUIRE(fs::exists(unpackedDir / "clip-b.bin"));

    // Removing a clip and packing again drops the unreferenced media on save (cleanup).
    reloaded.layers[0].clips[1].reset();
    ProjectMediaInfo cleanedMedia;
    REQUIRE(saveProject(project.string(), reloaded, nullptr, &packAll, nullptr, &cleanedMedia).ok);
    REQUIRE(cleanedMedia.resources.size() == 1);
    entries.clear();
    REQUIRE(listProjectArchive(project.string(), entries));
    bool hasA = false, hasB = false;
    for (const ProjectArchiveEntry& entry : entries) {
        if (entry.name.find("clip-a.bin") != std::string::npos) hasA = true;
        if (entry.name.find("clip-b.bin") != std::string::npos) hasB = true;
    }
    REQUIRE(hasA);
    REQUIRE_FALSE(hasB);

    fs::remove_all(dir, ec);
}

TEST_CASE("loaded clips get unique ids and normalised OBS sources") {
    const json doc = {
        {"next_id", 1},
        {"layers",
         json::array({json{{"name", "L1"},
                           {"clips", json::array({json{{"id", 0},
                                                      {"name", "A"},
                                                      {"source", {{"type", "video"},
                                                                  {"path", "C:/a.mov"}}}},
                                                     json{{"id", 5},
                                                          {"name", "B"},
                                                          {"source", {{"type", "image"},
                                                                      {"path", "C:/b.png"}}}}})}},
                      json{{"name", "L2"},
                           {"clips", json::array({json{{"id", 5},
                                                       {"name", "C"},
                                                       {"source", {{"type", "camera"},
                                                                   {"path", ""}}}}})}}})}};

    const Composition comp = doc.get<Composition>();
    REQUIRE(comp.layers.size() == 2);
    const auto& a = *comp.layers[0].clips[0];
    const auto& b = *comp.layers[0].clips[1];
    const auto& c = *comp.layers[1].clips[0];

    REQUIRE(a.id != 0);
    REQUIRE(b.id != 0);
    REQUIRE(c.id != 0);
    REQUIRE(a.id != b.id);
    REQUIRE(b.id != c.id);
    REQUIRE(a.id != c.id);
    REQUIRE(comp.next_id > std::max({a.id, b.id, c.id}));

    REQUIRE(a.source.at("type") == "obs");
    REQUIRE(a.source.at("id") == "ffmpeg_source");
    REQUIRE(a.source.at("settings").at("local_file") == "C:/a.mov");
    REQUIRE(b.source.at("id") == "image_source");
    REQUIRE(b.source.at("settings").at("file") == "C:/b.png");
    REQUIRE(c.source.at("id") == rona::platform_sources::kCamera);
}
TEST_CASE("modulation modes evaluate deterministically") {
    ModConfig config;
    config.min = 0.0f;
    config.max = 1.0f;
    config.base = 0.5f;
    config.depth = 1.0f;

    ModContext context;

    // Basic returns the base value, clamped.
    config.mode = ModMode::Basic;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));
    config.base = 4.0f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(1.0f));
    config.base = 0.5f;

    // BPM sync: sine at beat 0 is the mid point, quarter cycle is the peak (bipolar).
    config.mode = ModMode::BpmSync;
    config.polarity = ModPolarity::Bipolar;
    config.beats = 1.0f;
    config.shape = ModShape::Sine;
    context.beat = 0.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));
    context.beat = 0.25;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(1.0f));

    // Timeline runs from the global clock, loops over timeline_seconds, and sweeps the
    // modulation range full-scale regardless of the base value.
    config.mode = ModMode::Timeline;
    config.polarity = ModPolarity::Unipolar;
    config.pingPong = false;
    config.timelineSeconds = 4.0f;
    config.start = 0.0f;
    config.end = 1.0f;
    config.depth = 1.0f;
    config.modMin = 0.0f;
    config.modMax = 1.0f;
    config.base = 1.0f; // base at max (e.g. opacity 100%) must still animate
    context.time = 0.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.0f));
    context.time = 1.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.25f));
    context.time = 5.0; // one full 4 s cycle + 1 s
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.25f));

    // Timeline ping-pong maps 0.25 -> 0.5 and the range handles bound the sweep.
    config.pingPong = true;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));
    config.modMin = 0.2f;
    config.modMax = 0.7f;
    context.time = 4.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.2f));
    context.time = 2.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.7f));
    config.pingPong = false;
    config.modMin = 0.0f;
    config.modMax = 1.0f;

    // BPM sync cycles with beat / beats (4-beat cycle: peak at beat 1, back at beat 4).
    config.mode = ModMode::BpmSync;
    config.polarity = ModPolarity::Unipolar;
    config.shape = ModShape::Sine;
    config.beats = 4.0f;
    config.phase = 0.0f;
    config.base = 0.5f;
    context.beat = 0.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));
    context.beat = 1.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(1.0f));
    context.beat = 4.0;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));

    // AR envelope: attack 0.1 s, release 0.1 s.
    config.mode = ModMode::Envelope;
    config.envelope = EnvelopeShape::Ar;
    config.attack = 0.1f;
    config.release = 0.1f;
    REQUIRE(envelopeValue(config, 0.05) == Catch::Approx(0.5f));
    REQUIRE(envelopeValue(config, 0.15) == Catch::Approx(0.5f));
    REQUIRE(envelopeValue(config, 0.25) == Catch::Approx(0.0f));
    REQUIRE(envelopeValue(config, -1.0) == Catch::Approx(0.0f));

    // FFT uses the selected band and gain, and sweeps the modulation range directly so a
    // slice at base=1.0 (e.g. opacity 100%) still moves with the audio.
    config.mode = ModMode::CompositionFft;
    config.band = 1;
    config.gain = 2.0f;
    config.polarity = ModPolarity::Unipolar;
    config.base = 1.0f;
    config.modMin = 0.0f;
    config.modMax = 1.0f;
    config.depth = 1.0f;
    context.compositionFft = {0.1f, 0.2f, 0.3f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.4f));
    config.mode = ModMode::ClipFft;
    config.band = 2;
    config.gain = 1.0f;
    context.clipFft = {0.5f, 0.6f, 0.7f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.7f));
    // Bipolar FFT centres the modulation range around its midpoint.
    config.polarity = ModPolarity::Bipolar;
    context.clipFft = {0.0f, 1.0f, 0.5f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.5f));
    context.clipFft = {0.0f, 1.0f, 1.0f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(1.0f));
    context.clipFft = {0.0f, 1.0f, 0.0f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.0f));
    config.polarity = ModPolarity::Unipolar;
    context.compositionFft = {0.3f, 0.2f, 0.1f};
    config.mode = ModMode::ExternalFft;
    config.band = 0;
    context.externalFft = {0.9f, 0.0f, 0.0f};
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.9f));
    config.base = 0.5f;

    // Clip Position and CrossFader Phase follow their 0..1 progress window.
    config.mode = ModMode::ClipPosition;
    config.pingPong = false;
    config.start = 0.0f;
    config.end = 1.0f;
    context.clipProgress = 0.25f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.75f));
    REQUIRE(modModeFrom(toString(ModMode::ClipPosition)) == ModMode::ClipPosition);

    config.mode = ModMode::CrossfaderPhase;
    context.crossfaderPhase = 0.3f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.8f));
    REQUIRE(modModeFrom(toString(ModMode::CrossfaderPhase)) == ModMode::CrossfaderPhase);

    // Dashboard and ExternalControl map 0..1 directly across [modMin, modMax] regardless of base.
    config.mode = ModMode::Dashboard;
    config.base = 1.0f;
    config.modMin = 0.0f;
    config.modMax = 1.0f;
    config.depth = 1.0f;
    config.dashboard = 2;
    context.dashboard[2] = 0.0f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.0f));
    context.dashboard[2] = 0.4f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(0.4f));
    context.dashboard[2] = 1.0f;
    REQUIRE(evaluateModulation(config, context) == Catch::Approx(1.0f));
}

TEST_CASE("legacy modulation configs inherit the parameter range") {
    // Old projects stored modulation configs without the parameter bounds; ModConfig's
    // defaults (0..1) were then applied to non-unit parameters such as clip transforms.
    ModConfig legacy;
    legacy.mode = ModMode::Timeline;
    legacy.base = 0.0f;
    legacy.timelineSeconds = 4.0f;
    legacy.depth = 1.0f;
    legacy.polarity = ModPolarity::Unipolar;
    REQUIRE(legacy.min == Catch::Approx(0.0f));
    REQUIRE(legacy.max == Catch::Approx(1.0f));

    ModConfig normalized = legacy;
    normalizeModConfigRange(normalized, -200.0f, 200.0f);
    REQUIRE(normalized.min == Catch::Approx(-200.0f));
    REQUIRE(normalized.max == Catch::Approx(200.0f));
    REQUIRE(normalized.modMin == Catch::Approx(-200.0f));
    REQUIRE(normalized.modMax == Catch::Approx(200.0f));

    ModContext context;
    context.time = 1.0;
    // 25% of a full 4 s cycle across [-200, 200].
    REQUIRE(evaluateModulationInRange(legacy, -200.0f, 200.0f, context) ==
            Catch::Approx(-100.0f));

    // Explicit saved bounds are preserved; only default 0..1 bounds are migrated.
    ModConfig saved = legacy;
    saved.min = -50.0f;
    saved.max = 50.0f;
    saved.modMin = -50.0f;
    saved.modMax = 50.0f;
    normalizeModConfigRange(saved, -200.0f, 200.0f);
    REQUIRE(saved.min == Catch::Approx(-50.0f));
    REQUIRE(saved.max == Catch::Approx(50.0f));
    REQUIRE(saved.modMin == Catch::Approx(-50.0f));
    REQUIRE(saved.modMax == Catch::Approx(50.0f));

    // The effect-parameter path uses the same migration.
    Param param;
    param.value = 2.0f;
    param.mod_config = legacy;
    REQUIRE(evaluateParam(param, 0.0f, 100.0f, context) == Catch::Approx(25.0f));
}

TEST_CASE("modulation config round-trips through JSON") {
    ModConfig config;
    config.mode = ModMode::Envelope;
    config.base = 0.42f;
    config.min = 0.0f;
    config.max = 1.0f;
    config.depth = 0.8f;
    config.polarity = ModPolarity::Unipolar;
    config.envelope = EnvelopeShape::Adsr;
    config.attack = 0.2f;
    config.decay = 0.3f;
    config.sustain = 0.6f;
    config.release = 0.4f;
    config.external = ExternalKind::Osc;
    config.oscAddress = "/rona/test";
    config.modMin = 0.1f;
    config.modMax = 0.9f;
    config.drawer_open = true;

    const json encoded = config;
    const auto back = encoded.get<ModConfig>();
    REQUIRE(back == config);

    // Effect Param mod_config round-trips and evaluates across its spec range.
    const EffectSpec* bloomSpec = findEffectSpec("bloom");
    REQUIRE(bloomSpec != nullptr);
    Effect fx = makeEffect(*bloomSpec);
    fx.params["intensity"].value = 0.5f;
    fx.params["intensity"].mod_config.mode = ModMode::BpmSync;
    fx.params["intensity"].mod_config.beats = 1.0f;
    fx.params["intensity"].mod_config.shape = ModShape::Sine;
    fx.params["intensity"].mod_config.polarity = ModPolarity::Unipolar;
    fx.params["intensity"].mod_config.depth = 0.5f;
    fx.mix.value = 0.2f;
    fx.mix.mod_config.mode = ModMode::CompositionFft;
    fx.mix.mod_config.band = 0;
    fx.mix.mod_config.gain = 1.0f;
    fx.mix.mod_config.polarity = ModPolarity::Unipolar;
    fx.mix.mod_config.depth = 1.0f;

    const json fxJson = fx;
    const Effect fxBack = fxJson.get<Effect>();
    REQUIRE(fxBack.params.at("intensity").mod_config.mode == ModMode::BpmSync);
    REQUIRE(fxBack.mix.mod_config.mode == ModMode::CompositionFft);

    ModContext ctx;
    ctx.beat = 0.25; // peak of sine
    ctx.compositionFft = {0.6f, 0.0f, 0.0f};
    const auto evaluated = evaluateEffectChain({fxBack}, ctx);
    REQUIRE(evaluated.size() == 1);
    REQUIRE(evaluated[0].params.at("intensity").value > 0.5f);
    // FFT sweeps the modulation range directly: band Low at 0.6 -> mix 0.6 regardless of base.
    REQUIRE(evaluated[0].mix.value == Catch::Approx(0.6f));
}

TEST_CASE("autopilot picks the expected column") {
    const std::vector<bool> has = {true, false, true, true, false};

    REQUIRE_FALSE(autopilot_column(has, 0, Autopilot::Off).has_value());
    REQUIRE(autopilot_column(has, 0, Autopilot::Next) == 2);
    REQUIRE(autopilot_column(has, 3, Autopilot::Next) == 0);
    REQUIRE(autopilot_column(has, 2, Autopilot::Previous) == 0);
    REQUIRE(autopilot_column(has, 0, Autopilot::First) == 0);
    REQUIRE(autopilot_column(has, 0, Autopilot::Last) == 3);

    // Random picks among occupied columns only.
    REQUIRE(autopilot_column(has, 0, Autopilot::Random, 0.0) == 0);
    REQUIRE(autopilot_column(has, 0, Autopilot::Random, 0.99) == 3);

    const std::vector<bool> empty = {false, false};
    REQUIRE_FALSE(autopilot_column(empty, 0, Autopilot::Next).has_value());
}

TEST_CASE("enum names follow serde snake_case") {
    REQUIRE(to_string(BlendMode::Overlay) == "overlay");
    REQUIRE(to_string(PlayMode::OnceClear) == "once_clear");
    REQUIRE(to_string(Autopilot::Previous) == "previous");
    REQUIRE(to_string(CrossfadeCurve::FullCentre) == "full_centre");
    REQUIRE(to_string(ModSource::SmoothRandom) == "smooth_random");
    REQUIRE(blend_mode_from("darken") == BlendMode::Darken);
    REQUIRE(blend_mode_from("nope") == BlendMode::Normal);
}

TEST_CASE("default composition matches the Rust default") {
    const auto comp = Composition::create_default();
    REQUIRE(comp.version == 1);
    REQUIRE(comp.width == 1280);
    REQUIRE(comp.height == 720);
    REQUIRE(comp.bpm == Catch::Approx(120.0f));
    REQUIRE(comp.layers.size() == 3);
    REQUIRE(comp.columns.size() == 8);
    REQUIRE(comp.decks.size() == 1);
    REQUIRE(comp.next_id == 1);
    REQUIRE(comp.layers[0].clips.size() == 8);
    REQUIRE(comp.layers[0].transform.kind == "clip_transform");
    REQUIRE(comp.layers[0].look.kind == "layer_look");
    REQUIRE(comp.crossfader.position == Catch::Approx(0.5f));
}

TEST_CASE("composition round-trips through JSON") {
    auto comp = Composition::create_default();
    comp.name = "Test";

    Clip clip;
    clip.id = 7;
    clip.name = "Plasma";
    clip.source = json{{"type", "generator"}, {"kind", "plasma"}};
    clip.params = {0.1f, 0.2f, 0.3f, 0.4f};
    clip.speed = 1.5f;
    clip.bpm_multiplier = 0.5f;
    clip.play_mode_away = PlayModeAway::Continue;
    clip.autopilot_duration_type = AutopilotDuration::Beats;
    clip.autopilot_duration = 8.0f;
    clip.autopilot_random = AutopilotRandom::Other;
    clip.autopilot_loop = true;
    clip.color = 5;
    clip.fader_start = 1;
    clip.mods[0].source = ModSource::Bass;
    clip.play_mode = PlayMode::Bounce;
    clip.sync_beats = 4.0f;
    clip.effects.push_back(
        Effect{"invert", true, {{"amount", Param{0.5f, {}}}}, Param{1.0f, {}}});
    ModConfig mod;
    mod.mode = ModMode::BpmSync;
    mod.beats = 2.0f;
    mod.shape = ModShape::Triangle;
    clip.modulation["video/opacity"] = mod;
    clip.pos_x = 120.0f;
    clip.pos_y = -40.0f;
    clip.scale_x = 150.0f;
    clip.scale_y = 75.0f;
    clip.rotation_z = 30.0f;
    clip.anchor_x = 12.0f;
    clip.resize_mode = 2;
    clip.flip_h = true;
    clip.channels[0] = false;
    clip.volume_db = -6.0f;
    clip.sample_gain_db = -9.0f;
    clip.pan = 0.5f;
    clip.pitch = 1.5f;
    clip.stretch_mode = 2;
    clip.av_offset_ms = -35.0f;
    clip.clip_target = 2;
    clip.transport_mode = 1;
    clip.direction = 3;
    clip.beat_loop = 4;
    clip.beats = 8.0f;
    clip.in_point = 1.5f;
    clip.out_point = 7.5f;
    clip.cue_point = 4.25f;
    clip.cue_points = {2.0f, 5.0f};
    clip.playhead = 3.0;
    comp.layers[2].clips[5] = clip;
    comp.next_id = 8; // id 7 is in use
    comp.layers[2].blend = BlendMode::Add;
    comp.crossfader.position = 0.25f;
    comp.groups.push_back(
        LayerGroup{"Group", 0.8f, {}, BlendMode::Screen, false, false, {}});
    comp.layers[2].group = 0;

    const json encoded = comp;
    const auto back = encoded.get<Composition>();

    REQUIRE(back == comp);
    REQUIRE(back.layers[2].clips[5]->source["kind"] == "plasma");
    REQUIRE(back.layers[2].clips[5]->effects[0].params.at("amount").value ==
            Catch::Approx(0.5f));
    REQUIRE(back.layers[2].clips[5]->modulation.at("video/opacity").mode ==
            ModMode::BpmSync);
    REQUIRE(back.layers[2].clips[5]->modulation.at("video/opacity").beats ==
            Catch::Approx(2.0f));
    REQUIRE(back.layers[2].clips[5]->pos_x == Catch::Approx(120.0f));
    REQUIRE(back.layers[2].clips[5]->scale_y == Catch::Approx(75.0f));
    REQUIRE(back.layers[2].clips[5]->rotation_z == Catch::Approx(30.0f));
    REQUIRE(back.layers[2].clips[5]->resize_mode == 2);
    REQUIRE(back.layers[2].clips[5]->flip_h);
    REQUIRE_FALSE(back.layers[2].clips[5]->channels[0]);
    REQUIRE(back.layers[2].clips[5]->volume_db == Catch::Approx(-6.0f));
    REQUIRE(back.layers[2].clips[5]->sample_gain_db == Catch::Approx(-9.0f));
    REQUIRE(back.layers[2].clips[5]->pitch == Catch::Approx(1.5f));
    REQUIRE(back.layers[2].clips[5]->stretch_mode == 2);
    REQUIRE(back.layers[2].clips[5]->av_offset_ms == Catch::Approx(-35.0f));
    REQUIRE(back.layers[2].clips[5]->clip_target == 2);
    REQUIRE(back.layers[2].clips[5]->bpm_multiplier == Catch::Approx(0.5f));
    REQUIRE(back.layers[2].clips[5]->play_mode_away == PlayModeAway::Continue);
    REQUIRE(back.layers[2].clips[5]->autopilot_duration_type == AutopilotDuration::Beats);
    REQUIRE(back.layers[2].clips[5]->autopilot_duration == Catch::Approx(8.0f));
    REQUIRE(back.layers[2].clips[5]->autopilot_random == AutopilotRandom::Other);
    REQUIRE(back.layers[2].clips[5]->autopilot_loop);
    REQUIRE(back.layers[2].clips[5]->color == 5);
    REQUIRE(back.layers[2].clips[5]->fader_start == 1);
    REQUIRE(back.layers[2].clips[5]->transport_mode == 1);
    REQUIRE(back.layers[2].clips[5]->direction == 3);
    REQUIRE(back.layers[2].clips[5]->beat_loop == 4);
    REQUIRE(back.layers[2].clips[5]->beats == Catch::Approx(8.0f));
    REQUIRE(back.layers[2].clips[5]->in_point == Catch::Approx(1.5f));
    REQUIRE(back.layers[2].clips[5]->out_point == Catch::Approx(7.5f));
    REQUIRE(back.layers[2].clips[5]->cue_point == Catch::Approx(4.25f));
    REQUIRE(back.layers[2].clips[5]->cue_points.size() == 2);
    REQUIRE(back.layers[2].clips[5]->cue_points[1] == Catch::Approx(5.0f));
    REQUIRE(back.layers[2].clips[5]->playhead == Catch::Approx(3.0));
}

TEST_CASE("clip play start is independent from trim In/Out") {
    Clip clip;
    clip.media_secs = 10.0;
    // Legacy default: no explicit cue -> start follows trim In.
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(0.0));
    clip.in_point = 1.5f;
    clip.out_point = 7.5f;
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(1.5));

    // Explicit cue inside the trim window starts there; loop bounds stay In/Out.
    clip.cue_point = 4.25f;
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(4.25));
    REQUIRE(clipTrimInSeconds(clip, 10.0) == Catch::Approx(1.5));
    REQUIRE(clipTrimOutSeconds(clip, 10.0) == Catch::Approx(7.5));

    // A stale cue outside In/Out is clamped into the playable window.
    clip.cue_point = 0.25f;
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(1.5));
    clip.cue_point = 9.0f;
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(7.5));

    // Open Out falls back to media duration.
    clip.out_point = -1.0f;
    clip.cue_point = 9.0f;
    REQUIRE(clipPlayStartSeconds(clip, 10.0) == Catch::Approx(9.0));

    // JSON round-trip keeps the field and its default.
    const json encoded = clip;
    REQUIRE(encoded.at("cue_point") == Catch::Approx(9.0f));
    const auto decoded = encoded.get<Clip>();
    REQUIRE(decoded.cue_point == Catch::Approx(9.0f));
    const auto legacy = json{{"id", 3}}.get<Clip>();
    REQUIRE(legacy.cue_point == Catch::Approx(-1.0f));
}

TEST_CASE("missing optional fields fall back to defaults") {
    const json j = {{"name", "Legacy"}, {"width", 1920}, {"height", 1080}};
    const auto comp = j.get<Composition>();
    REQUIRE(comp.version == 1);
    REQUIRE(comp.bpm == Catch::Approx(120.0f));
    REQUIRE(comp.reactivity == Catch::Approx(1.0f));
    REQUIRE(comp.current_deck == 0);
    REQUIRE(comp.master == Catch::Approx(1.0f));
    REQUIRE(comp.layers.empty());
}

TEST_CASE("clip playback rate follows timeline speed or bpm multiplier") {
    Clip clip;
    clip.transport_mode = 0;
    clip.speed = 1.5f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(1.5f));
    clip.speed = 5.0f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(2.0f));

    clip.transport_mode = 1;
    clip.bpm_multiplier = 0.0625f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(0.0625f));
    REQUIRE(clipSpeedPercent(clip) == 6);
    clip.bpm_multiplier = 0.0f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(0.0f));
    REQUIRE(clipSpeedPercent(clip) == 100);
    clip.bpm_multiplier = 8.0f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(2.0f));
    REQUIRE(clipSpeedPercent(clip) == 200);
    clip.bpm_multiplier = 0.5f;
    REQUIRE(clipSpeedPercent(clip) == 50);

    // In BPM clock mode playback follows the project BPM, with 120 BPM as the reference:
    // multiplier 1 = native speed at 120, faster at higher BPM, slower at lower BPM.
    clip.transport_mode = 1;
    clip.bpm_multiplier = 1.0f;
    REQUIRE(clipPlaybackRate(clip) == Catch::Approx(1.0f));
    REQUIRE(clipPlaybackRate(clip, 60.0f) == Catch::Approx(0.5f));
    REQUIRE(clipPlaybackRate(clip, 120.0f) == Catch::Approx(1.0f));
    REQUIRE(clipPlaybackRate(clip, 150.0f) == Catch::Approx(1.25f));
    REQUIRE(clipSpeedPercent(clip, 150.0f) == 125);
    REQUIRE(clipPlaybackRate(clip, 300.0f) == Catch::Approx(2.0f)); // clamped to 2x
    clip.bpm_multiplier = 0.5f;
    REQUIRE(clipPlaybackRate(clip, 240.0f) == Catch::Approx(1.0f));
    REQUIRE(clipPlaybackRate(clip, 60.0f) == Catch::Approx(0.25f));
    // Changing the BPM changes whether the audio stretcher is needed for pitch lock.
    clip.bpm_multiplier = 1.0f;
    REQUIRE_FALSE(clipNeedsStretch(clip, 120.0f));
    REQUIRE(clipNeedsStretch(clip, 140.0f));
    REQUIRE(clipNeedsStretch(clip, 60.0f));
    // Timeline mode ignores BPM entirely.
    clip.transport_mode = 0;
    clip.speed = 0.75f;
    REQUIRE(clipPlaybackRate(clip, 180.0f) == Catch::Approx(0.75f));
}

TEST_CASE("trimmed loop clips follow the BPM grid and use the engine loop") {
    auto mediaClip = [](const char* file) {
        Clip clip;
        clip.source = json{{"id", "ffmpeg_source"},
                           {"type", "obs"},
                           {"settings", json{{"local_file", file}}}};
        clip.play_mode = PlayMode::Loop;
        return clip;
    };

    // One project beat in media seconds = playback rate x 60 / BPM.
    Clip clip = mediaClip("clip.mp4");
    clip.transport_mode = 0;
    clip.speed = 1.0f;
    REQUIRE(clipBeatSeconds(clip, 120.0f) == Catch::Approx(0.5));
    REQUIRE(clipBeatSeconds(clip, 90.0f) == Catch::Approx(0.6666667));
    clip.speed = 1.5f;
    REQUIRE(clipBeatSeconds(clip, 120.0f) == Catch::Approx(0.75));

    // BPM transport: a loop trimmed to N beats stays N beats at any project tempo because
    // the media grid scales with the playback rate.
    clip.transport_mode = 1;
    clip.bpm_multiplier = 1.0f;
    clip.in_point = 0.5f;
    clip.out_point = 2.5f; // 2.0 s of media
    for (float bpm : {90.0f, 120.0f, 150.0f}) {
        const double grid = clipBeatSeconds(clip, bpm);
        const double loopMedia = clip.out_point - clip.in_point;
        const double beats = loopMedia / grid;
        const double wallSeconds = loopMedia / clipPlaybackRate(clip, bpm);
        REQUIRE(beats == Catch::Approx(4.0));
        REQUIRE(wallSeconds == Catch::Approx(4.0 * 60.0 / bpm));
    }

    // A trimmed forward Loop media clip is routed through the engine clock + rona_media.
    REQUIRE(clipNeedsPreciseTrimLoop(clip));
    REQUIRE(clipUsesEngineLoopVideo(clip));
    // Untrimmed loops also follow the engine clock for video: OBS's own loop clock uses
    // the container duration while the engine loops on the audio duration, so repeated
    // cycles drift and UI keyframe-seek corrections make the picture lag behind.
    Clip untrimmed = clip;
    untrimmed.in_point = -1.0f;
    untrimmed.out_point = -1.0f;
    REQUIRE_FALSE(clipNeedsPreciseTrimLoop(untrimmed));
    REQUIRE(clipUsesEngineLoopVideo(untrimmed));
    // Timeline-mode untrimmed loop (the default for imported media clips) uses it too.
    Clip timelineLoop = untrimmed;
    timelineLoop.transport_mode = 0;
    REQUIRE(clipUsesEngineLoopVideo(timelineLoop));
    // Frozen BPM clips and non-loop modes are not engine loops.
    Clip frozen = clip;
    frozen.bpm_multiplier = 0.0f;
    REQUIRE_FALSE(clipNeedsPreciseTrimLoop(frozen));
    Clip once = clip;
    once.play_mode = PlayMode::OnceClear;
    REQUIRE_FALSE(clipNeedsPreciseTrimLoop(once));
    // Audio-only files still use the engine clock for tight loops, but keep no video
    // decoder (no rona_media swap).
    Clip audioOnly = mediaClip("loop.mp3");
    audioOnly.in_point = 0.0f;
    audioOnly.out_point = 1.0f;
    REQUIRE(clipNeedsPreciseTrimLoop(audioOnly));
    REQUIRE_FALSE(clipUsesEngineLoopVideo(audioOnly));
    // Non-media sources never take the media engine loop path.
    Clip nodes = clip;
    nodes.source = json{{"id", "rona_nodes"}, {"type", "obs"}, {"settings", json::object()}};
    REQUIRE_FALSE(clipNeedsPreciseTrimLoop(nodes));
}

TEST_CASE("null optionals load as empty") {
    const Clip clip;
    const json j = clip;
    REQUIRE(j["sync_beats"].is_null());
    REQUIRE(j["media_secs"].is_null());

    const auto back = j.get<Clip>();
    REQUIRE_FALSE(back.sync_beats.has_value());
    REQUIRE_FALSE(back.duration.has_value());
    REQUIRE(back.transform.kind == "clip_transform");
}

// --- HTML / browser sources in a packaged project -------------------------

TEST_CASE("project packages a local html page for browser clips") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-html-package-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const fs::path page = dir / "page with space.html";
    {
        std::ofstream out(page);
        out << "<html><body>Rona</body></html>";
    }

    // Minimal encoder/decoder so the test does not depend on Qt's QUrl.
    auto encode = [](const std::string& path) {
        std::string url = "file:///";
        for (unsigned char c : path) {
            if (c == '\\') url += '/';
            else if (c == ' ') url += "%20";
            else url += static_cast<char>(c);
        }
        return url;
    };
    auto decode = [](const std::string& url) {
        std::string text = url.rfind("file:///", 0) == 0 ? url.substr(8) : url;
        std::string out;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '%' && i + 2 < text.size()) {
                out += static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else {
                out += text[i];
            }
        }
        return out;
    };

    Composition comp;
    comp.columns.push_back(Column{"Column 1"});
    Layer layer;
    layer.name = "Layer 1";
    Clip clip;
    clip.id = 1;
    clip.name = "HTML";
    clip.source = json{{"type", "obs"},
                       {"id", "browser_source"},
                       {"settings", json{{"url", encode(page.string())},
                                         {"local_file", true},
                                         {"width", 1280},
                                         {"height", 720}}}};
    layer.clips.push_back(clip);
    comp.layers.push_back(layer);

    const fs::path project = dir / "html.rona";
    const auto saved = saveProject(project.string(), comp);
    REQUIRE(saved.ok);

    Composition loaded;
    const auto result = loadProject(project.string(), loaded);
    REQUIRE(result.ok);
    REQUIRE(loaded.layers.size() == 1);
    REQUIRE(loaded.layers[0].clips.size() == 1);
    REQUIRE(loaded.layers[0].clips[0].has_value());

    const json& settings = loaded.layers[0].clips[0]->source["settings"];
    const std::string url = settings.value("url", std::string());
    INFO("url after load: " << url);
    REQUIRE(url.rfind("file:///", 0) == 0);
    const std::string path = decode(url);
    REQUIRE(fs::is_regular_file(path, ec));
    REQUIRE(fs::path(path).filename() == "page with space.html");

    fs::remove_all(dir, ec);
}

TEST_CASE("clip virtual input recording round-trips") {
    Clip clip;
    clip.input_recording =
        json{{"enabled", true},
             {"loop", false},
             {"events", json::array({json{{"t", 0.25}, {"type", "move"}, {"x", 10}, {"y", 20}},
                                     json{{"t", 0.75}, {"type", "wheel"}, {"delta", 240}}})}};

    const json j = clip;
    const auto back = j.get<Clip>();
    REQUIRE(back.input_recording == clip.input_recording);
    REQUIRE(back.input_recording["events"].size() == 2);
}

TEST_CASE("audio cache serves decoded chunks and reports gaps") {
    using rona::media::AudioCache;
    AudioCache cache;
    cache.setDurationSeconds(1.0);
    REQUIRE(cache.durationSeconds() == Catch::Approx(1.0));

    std::vector<float> left(AudioCache::kChunkFrames, 0.25f);
    std::vector<float> right(AudioCache::kChunkFrames, -0.5f);
    cache.write(0, left.data(), right.data(), AudioCache::kChunkFrames);

    std::vector<float> out(AudioCache::kChunkFrames, 9.0f);
    cache.read(0, 0, 1000, out.data());
    REQUIRE(out[0] == Catch::Approx(0.25f));
    REQUIRE(out[999] == Catch::Approx(0.25f));
    REQUIRE(cache.wantedFrame() == -1);

    cache.read(1, 0, 1000, out.data());
    REQUIRE(out[0] == Catch::Approx(-0.5f));

    // A range that was never decoded reads as silence and names the missing chunk.
    cache.read(0, AudioCache::kChunkFrames * 3, 100, out.data());
    REQUIRE(out[0] == Catch::Approx(0.0f));
    REQUIRE(cache.wantedFrame() == AudioCache::kChunkFrames * 3);

    // Filling it clears the request.
    cache.write(AudioCache::kChunkFrames * 3, left.data(), right.data(), 100);
    REQUIRE(cache.wantedFrame() == -1);
}

TEST_CASE("project packaging carries an HTML page with its assets") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-html-package-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "site" / "img", ec);
    fs::create_directories(dir / "site" / "css", ec);

    const auto write = [](const fs::path& file, const std::string& text) {
        std::ofstream out(file, std::ios::binary);
        out << text;
    };
    write(dir / "site" / "page.html",
          "<html><head><link rel=\"stylesheet\" href=\"css/style.css\">"
          "<script src=\"app.js\"></script></head>"
          "<body style=\"background:url('img/logo.png')\"><img src=\"img/logo.png\">"
          "<a href=\"https://example.com/remote.css\">x</a></body></html>");
    write(dir / "site" / "app.js", "console.log('hi')");
    write(dir / "site" / "css" / "style.css", "body{background:url(../img/bg.png)}");
    write(dir / "site" / "img" / "logo.png", "png");
    write(dir / "site" / "img" / "bg.png", "png");

    std::string pageUrl = "file:///" + (dir / "site" / "page.html").generic_string();
#if defined(_WIN32)
    pageUrl.erase(7, 1); // drop the leading slash before the drive letter
#endif

    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 7;
    clip.name = "Page";
    clip.source = json{{"type", "obs"},
                       {"id", "browser_source"},
                       {"settings",
                        json{{"local_file", true},
                             {"url", pageUrl},
                             {"width", 1280},
                             {"height", 720}}}};
    comp.layers[0].clips[0] = clip;

    const fs::path project = dir / "page.rona";
    ProjectSaveOptions packOptions;
    packOptions.autoPack = true;
    const auto saved = saveProject(project.string(), comp, nullptr, &packOptions);
    REQUIRE(saved.ok);

    Composition loaded;
    const auto result = loadProject(project.string(), loaded);
    REQUIRE(result.ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    const auto& settings = loaded.layers[0].clips[0]->source.at("settings");
    const std::string url = settings.value("url", std::string());
    REQUIRE(url.find("/page/page.html") != std::string::npos);

    const fs::path unpacked = fs::path(url.substr(8));
    REQUIRE(fs::exists(unpacked));
    const fs::path folder = unpacked.parent_path();
    // Sibling assets keep their relative layout, so the page still finds them.
    REQUIRE(fs::exists(folder / "app.js"));
    REQUIRE(fs::exists(folder / "css" / "style.css"));
    REQUIRE(fs::exists(folder / "img" / "logo.png"));
    REQUIRE(fs::exists(folder / "img" / "bg.png")); // referenced from the css
}

TEST_CASE("clip item rect: resize modes, position and scale") {
    rona::core::Clip clip;
    // 1280x720 source into a 1280x720 composition.
    clip.resize_mode = 1; // Fit
    auto rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 1280.0f, 720.0f);
    REQUIRE(rect.w == Catch::Approx(1280.0f));
    REQUIRE(rect.h == Catch::Approx(720.0f));
    REQUIRE(rect.cx == Catch::Approx(640.0f));
    REQUIRE(rect.cy == Catch::Approx(360.0f));

    // Fit keeps aspect: a 640x480 source inside 1280x720 fills the height.
    rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 640.0f, 480.0f);
    REQUIRE(rect.h == Catch::Approx(720.0f));
    REQUIRE(rect.w == Catch::Approx(960.0f));

    // Fill covers the canvas instead.
    clip.resize_mode = 0;
    rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 640.0f, 480.0f);
    REQUIRE(rect.w == Catch::Approx(1280.0f));
    REQUIRE(rect.h == Catch::Approx(960.0f));

    // Stretch is exactly the canvas.
    clip.resize_mode = 2;
    rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 640.0f, 480.0f);
    REQUIRE(rect.w == Catch::Approx(1280.0f));
    REQUIRE(rect.h == Catch::Approx(720.0f));

    // Position is a percentage of the composition, scale a percentage of the fit.
    clip.resize_mode = 1;
    clip.pos_x = 50.0f;
    clip.pos_y = -25.0f;
    clip.scale_x = 50.0f;
    clip.scale_y = 25.0f;
    rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 1280.0f, 720.0f);
    REQUIRE(rect.cx == Catch::Approx(640.0f + 640.0f));
    REQUIRE(rect.cy == Catch::Approx(360.0f - 180.0f));
    REQUIRE(rect.w == Catch::Approx(640.0f));
    REQUIRE(rect.h == Catch::Approx(180.0f));

    // An explicit box wins over the resize mode.
    clip.width = 300;
    clip.height = 0; // keep aspect from the source
    rect = rona::core::clipItemRect(clip, 1280.0f, 720.0f, 640.0f, 480.0f);
    REQUIRE(rect.w == Catch::Approx(300.0f * 0.5f));
    REQUIRE(rect.h == Catch::Approx(300.0f * 480.0f / 640.0f * 0.25f));
}

TEST_CASE("fit region keeps the canvas aspect for every mode but stretch") {
    using rona::core::FitMode;
    using rona::core::fitRegion;

    // 16:9 canvas inside a 345x189 monitor: Fit is the full width, bars top and bottom.
    auto region = fitRegion(1920.0f, 1080.0f, 345.0f, 189.0f, FitMode::Fit);
    REQUIRE(region.w == Catch::Approx(336.0f));
    REQUIRE(region.h == Catch::Approx(189.0f));
    REQUIRE(region.x == Catch::Approx(4.5f));
    REQUIRE(region.y == Catch::Approx(0.0f));

    // The canvas aspect survives every mode that is not Stretch.
    for (FitMode mode : {FitMode::Fit, FitMode::Fill, FitMode::OneToOne}) {
        const auto r = fitRegion(1920.0f, 1080.0f, 400.0f, 300.0f, mode);
        REQUIRE(r.w / r.h == Catch::Approx(1920.0f / 1080.0f));
        REQUIRE(r.x == Catch::Approx((400.0f - r.w) * 0.5f));
        REQUIRE(r.y == Catch::Approx((300.0f - r.h) * 0.5f));
    }

    // Fill covers the view.
    region = fitRegion(1920.0f, 1080.0f, 400.0f, 300.0f, FitMode::Fill);
    REQUIRE(region.h == Catch::Approx(300.0f));
    REQUIRE(region.w == Catch::Approx(533.3333f));
    REQUIRE(region.x == Catch::Approx(-66.6666f));

    // Stretch is the only mode that follows the view aspect exactly.
    region = fitRegion(1920.0f, 1080.0f, 400.0f, 300.0f, FitMode::Stretch);
    REQUIRE(region.x == Catch::Approx(0.0f));
    REQUIRE(region.y == Catch::Approx(0.0f));
    REQUIRE(region.w == Catch::Approx(400.0f));
    REQUIRE(region.h == Catch::Approx(300.0f));

    // 1:1 maps canvas pixels to view pixels.
    region = fitRegion(1920.0f, 1080.0f, 800.0f, 600.0f, FitMode::OneToOne);
    REQUIRE(region.w == Catch::Approx(1920.0f));
    REQUIRE(region.h == Catch::Approx(1080.0f));
    REQUIRE(region.x == Catch::Approx(-560.0f));
    REQUIRE(region.y == Catch::Approx(-240.0f));

    // Degenerate sizes never divide by zero.
    region = fitRegion(0.0f, 0.0f, 400.0f, 300.0f, FitMode::Fit);
    REQUIRE_FALSE(region.valid());
}

TEST_CASE("transform hit test finds body, handles and ignores outside") {
    using rona::core::TransformHandle;
    rona::core::TransformRect rect;
    rect.cx = 100.0f;
    rect.cy = 100.0f;
    rect.w = 200.0f;
    rect.h = 100.0f;

    REQUIRE(rona::core::hitTest(rect, 100.0f, 100.0f, 6.0f) == TransformHandle::Move);
    REQUIRE(rona::core::hitTest(rect, 0.0f, 50.0f, 6.0f) == TransformHandle::NW);
    REQUIRE(rona::core::hitTest(rect, 200.0f, 50.0f, 6.0f) == TransformHandle::NE);
    REQUIRE(rona::core::hitTest(rect, 200.0f, 150.0f, 6.0f) == TransformHandle::SE);
    REQUIRE(rona::core::hitTest(rect, 0.0f, 150.0f, 6.0f) == TransformHandle::SW);
    REQUIRE(rona::core::hitTest(rect, 100.0f, 150.0f, 6.0f) == TransformHandle::S);
    REQUIRE(rona::core::hitTest(rect, 400.0f, 400.0f, 6.0f) == TransformHandle::None);

    // Rotated 45°: a point on the rotated body (local 0,-40) is still inside…
    rect.rotation = 45.0f;
    const float c45 = 0.70710678f;
    const float worldX = 100.0f + (0.0f * c45 - (-40.0f) * c45);
    const float worldY = 100.0f + (0.0f * c45 + (-40.0f) * c45);
    REQUIRE(rona::core::hitTest(rect, worldX, worldY, 2.0f) == TransformHandle::Move);
    // …while the corner of the axis-aligned box falls outside it.
    REQUIRE(rona::core::hitTest(rect, 200.0f, 150.0f, 2.0f) == TransformHandle::None);
}

TEST_CASE("scale drag keeps the opposite edge and can preserve aspect") {
    using rona::core::TransformHandle;
    rona::core::TransformRect rect;
    rect.cx = 100.0f;
    rect.cy = 100.0f;
    rect.w = 200.0f;
    rect.h = 100.0f;

    // Drag the east handle 40px right: width grows, the west edge stays at x = 0.
    auto grown = rona::core::scaleRect(rect, TransformHandle::E, 240.0f, 100.0f, false, false);
    REQUIRE(grown.w == Catch::Approx(240.0f));
    REQUIRE(grown.cx - grown.w * 0.5f == Catch::Approx(0.0f));
    REQUIRE(grown.h == Catch::Approx(100.0f));

    // Corner with aspect lock keeps 2:1.
    auto corner = rona::core::scaleRect(rect, TransformHandle::SE, 300.0f, 200.0f, true, false);
    REQUIRE(corner.w / corner.h == Catch::Approx(2.0f).epsilon(0.01));

    // Alt drags from the centre, so the centre stays put.
    auto centred = rona::core::scaleRect(rect, TransformHandle::E, 180.0f, 100.0f, false, true);
    REQUIRE(centred.cx == Catch::Approx(100.0f));
    REQUIRE(centred.w == Catch::Approx(160.0f));
}

TEST_CASE("transform snapping pulls edges and centre onto the canvas guides") {
    rona::core::TransformRect rect;
    rect.cx = 100.0f;
    rect.cy = 50.0f;
    rect.w = 200.0f;
    rect.h = 100.0f;

    // Left edge at 0 already; moving 3px right should snap back to the canvas edge.
    rect.cx = 103.0f;
    auto snap = rona::core::snapOffset(rect, 1280.0f, 720.0f, 8.0f);
    REQUIRE(snap.snappedX);
    REQUIRE(snap.dx == Catch::Approx(-3.0f));

    // Centre close to the horizontal middle.
    rect.cx = 638.0f;
    snap = rona::core::snapOffset(rect, 1280.0f, 720.0f, 8.0f);
    REQUIRE(snap.snappedX);
    REQUIRE(rect.cx + snap.dx == Catch::Approx(640.0f));
}

TEST_CASE("layer control fields round-trip and default for legacy projects") {
    Layer layer;
    layer.name = "Deck";
    layer.opacity = 0.6f;
    layer.master = 0.75f;
    layer.volume = 0.4f;
    layer.pan = -0.3f;
    layer.transition_blend = BlendMode::Screen;
    layer.ignore_column = 1;
    layer.color = 4;
    layer.audio_output = 2;

    const json encoded = layer;
    const auto back = encoded.get<Layer>();
    REQUIRE(back == layer);
    REQUIRE(back.master == Catch::Approx(0.75f));
    REQUIRE(back.volume == Catch::Approx(0.4f));
    REQUIRE(back.pan == Catch::Approx(-0.3f));
    REQUIRE(back.transition_blend.has_value());
    REQUIRE(*back.transition_blend == BlendMode::Screen);
    REQUIRE(back.ignore_column == 1);
    REQUIRE(back.color == 4);
    REQUIRE(back.audio_output == 2);

    const json legacy = {{"name", "Old"}, {"opacity", 0.5f}};
    const auto old = legacy.get<Layer>();
    REQUIRE(old.master == Catch::Approx(1.0f));
    REQUIRE(old.volume == Catch::Approx(1.0f));
    REQUIRE(old.pan == Catch::Approx(0.0f));
    REQUIRE_FALSE(old.transition_blend.has_value());
    REQUIRE(old.ignore_column == 0);
    REQUIRE(old.color == 0);
    REQUIRE(old.audio_output == 0);
}

TEST_CASE("audio bus routing scales volume and pan") {
    const std::vector<AudioBus> buses = {AudioBus{"Drums", 0.5f, -0.25f, false},
                                         AudioBus{"Muted", 1.0f, 0.0f, true}};
    LayerGain gain;
    gain.audio = 0.8f;
    gain.pan = 0.2f;

    // Master (0) and an unknown index leave the gain untouched.
    REQUIRE(routeThroughAudioBus(gain, buses, 0).audio == Catch::Approx(0.8f));
    REQUIRE(routeThroughAudioBus(gain, buses, 3).audio == Catch::Approx(0.8f));
    REQUIRE(routeThroughAudioBus(gain, buses, 0).pan == Catch::Approx(0.2f));

    const LayerGain drums = routeThroughAudioBus(gain, buses, 1);
    REQUIRE(drums.audio == Catch::Approx(0.4f));
    REQUIRE(drums.pan == Catch::Approx(-0.05f));

    const LayerGain muted = routeThroughAudioBus(gain, buses, 2);
    REQUIRE(muted.audio == Catch::Approx(0.0f));

    // Pan is clamped after the bus offset.
    gain.pan = 0.9f;
    REQUIRE(routeThroughAudioBus(gain, buses, 1).pan == Catch::Approx(0.65f));

    // The composition round-trips buses and repairs an out-of-range layer route.
    Composition comp;
    comp.audio_buses = buses;
    LayerAudioFxSpec reverb;
    reverb.kind = "reverb";
    reverb.params = json{{"wet", 0.7}};
    reverb.mix = 0.5f;
    LayerAudioFxSpec vst;
    vst.kind = "vst";
    vst.plugin_path = "C:/Program Files/Common Files/VST3/TestFx.vst3";
    vst.plugin_name = "Test FX";
    vst.state_b64 = "c3RhdGU=";
    vst.enabled = false;
    vst.mix = 0.25f;
    comp.audio_effects = {reverb, vst};
    comp.layers.resize(1);
    comp.layers[0].audio_output = 2;
    const json encoded = comp;
    const auto back = encoded.get<Composition>();
    REQUIRE(back.audio_buses == buses);
    REQUIRE(back.audio_effects == comp.audio_effects);
    REQUIRE(back.layers[0].audio_output == 2);

    comp.layers[0].audio_output = 5;
    const auto repaired = json(comp).get<Composition>();
    REQUIRE(repaired.layers[0].audio_output == 0);
}


TEST_CASE("layer gain combines M, A, V, gate and crossfader") {
    Layer layer;
    Crossfader crossfader;
    crossfader.position = 0.5f;
    Clip clip;
    clip.volume_db = 0.0f;
    clip.pan = 0.0f;

    LayerGain gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));
    REQUIRE(gain.pan == Catch::Approx(0.0f));

    // M kills video and audio.
    layer.master = 0.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    REQUIRE(gain.audio == Catch::Approx(0.0f));
    layer.master = 1.0f;

    // V only affects video, A only affects audio.
    layer.opacity = 0.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));
    layer.opacity = 1.0f;
    layer.volume = 0.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(0.0f));
    layer.volume = 1.0f;

    // Bypass gates both tracks.
    layer.bypass = true;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    REQUIRE(gain.audio == Catch::Approx(0.0f));
    layer.bypass = false;

    // Solo elsewhere gates this layer, solo on this layer keeps it open.
    gain = layerGain(layer, crossfader, 1.0f, &clip, true);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    REQUIRE(gain.audio == Catch::Approx(0.0f));
    layer.solo = true;
    gain = layerGain(layer, crossfader, 1.0f, &clip, true);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));
    layer.solo = false;

    // Clip volume is applied to audio only.
    clip.volume_db = -6.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(0.501187f));
    clip.volume_db = 0.0f;

    // Sample gain is independent: it must not alter layerGain (layer/MIDI instrument volume).
    clip.sample_gain_db = -12.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));
    REQUIRE(sampleGainLinear(clip.sample_gain_db) == Catch::Approx(0.251188f));
    clip.sample_gain_db = 0.0f;
    REQUIRE(sampleGainLinear(clip.sample_gain_db) == Catch::Approx(1.0f));

    // Crossfader endpoints silence the opposite side; None ignores the position.
    layer.crossfade = CrossfadeSide::A;
    crossfader.position = 1.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    REQUIRE(gain.audio == Catch::Approx(0.0f));
    crossfader.position = 0.0f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));
    layer.crossfade = CrossfadeSide::B;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.0f));
    layer.crossfade = CrossfadeSide::None;
    crossfader.position = 0.25f;
    gain = layerGain(layer, crossfader, 1.0f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(1.0f));
    REQUIRE(gain.audio == Catch::Approx(1.0f));

    // Composition master multiplies both tracks.
    gain = layerGain(layer, crossfader, 0.5f, &clip, false);
    REQUIRE(gain.video == Catch::Approx(0.5f));
    REQUIRE(gain.audio == Catch::Approx(0.5f));
}

TEST_CASE("layer and clip pan are clamped to the stereo field") {
    Layer layer;
    Crossfader crossfader;
    Clip clip;
    layer.pan = 0.9f;
    clip.pan = 0.5f;
    REQUIRE(layerGain(layer, crossfader, 1.0f, &clip, false).pan == Catch::Approx(1.0f));
    layer.pan = -0.9f;
    clip.pan = -0.5f;
    REQUIRE(layerGain(layer, crossfader, 1.0f, &clip, false).pan == Catch::Approx(-1.0f));
    layer.pan = 0.25f;
    clip.pan = -0.5f;
    REQUIRE(layerGain(layer, crossfader, 1.0f, &clip, false).pan == Catch::Approx(-0.25f));
}

TEST_CASE("Studio program view applies live layer performance controls") {
    Composition live;
    live.layers.resize(2);
    live.layers[0].clips.resize(2);
    live.layers[0].clips[0] = Clip{};
    live.layers[0].clips[0]->id = 11;
    live.layers[0].clips[0]->volume_db = 0.0f;
    live.layers[0].clips[1] = Clip{};
    live.layers[0].clips[1]->id = 12;
    live.master = 1.0f;

    rona::render::MixState state;
    state.comp = &live;
    state.layers.resize(2);
    state.layers[0].active = 0;
    state.layers[0].clip_id = 11;
    state.studioMode = true;
    rona::render::takeProgram(state);

    // Layer Control faders/gates stay live performance controls in Studio: V, M, A, blend.
    live.master = 0.8f;
    live.layers[0].opacity = 0.5f;
    live.layers[0].master = 0.5f;
    live.layers[0].volume = 0.5f;
    live.layers[0].blend = BlendMode::Add;

    rona::render::ProgramView view = rona::render::takeProgramView(state);
    REQUIRE(view.valid);
    REQUIRE(view.layers.size() == 2);
    REQUIRE(view.layers[0].clip.has_value());
    REQUIRE(view.layers[0].clip->id == 11);
    REQUIRE(view.layers[0].opacity == Catch::Approx(0.5f));
    REQUIRE(view.layers[0].blend == BlendMode::Add);
    REQUIRE(view.layers[0].video == Catch::Approx(0.2f));
    REQUIRE(view.layers[0].audio == Catch::Approx(0.2f));

    // Bypass and solo gate the taken program from the live layer state.
    live.layers[0].bypass = true;
    view = rona::render::takeProgramView(state);
    REQUIRE(view.layers[0].video == Catch::Approx(0.0f));
    REQUIRE(view.layers[0].audio == Catch::Approx(0.0f));
    live.layers[0].bypass = false;
    live.layers[1].solo = true;
    view = rona::render::takeProgramView(state);
    REQUIRE(view.any_solo);
    REQUIRE(view.layers[0].video == Catch::Approx(0.0f));
    REQUIRE(view.layers[0].audio == Catch::Approx(0.0f));
    live.layers[1].solo = false;

    // Clip selection still comes from the snapshot until the next Take.
    state.layers[0].active = 1;
    state.layers[0].clip_id = 12;
    view = rona::render::takeProgramView(state);
    REQUIRE(view.layers[0].clip.has_value());
    REQUIRE(view.layers[0].clip->id == 11);
}

TEST_CASE("Animation Transform keyframes evaluate and round-trip") {
    NodeAnimation anim;
    anim.duration = 2.0;
    anim.loop = true;
    NodeAnimationTrack xTrack;
    xTrack.property = "x";
    xTrack.keys = {{0.0, 0.0, "linear"}, {1.0, 50.0, "linear"}};
    anim.tracks.push_back(xTrack);
    NodeAnimationTrack rotTrack;
    rotTrack.property = "rotation";
    rotTrack.keys = {{0.0, 0.0, "hold"}, {1.0, 90.0, "linear"}};
    anim.tracks.push_back(rotTrack);
    NodeAnimationTrack opacityTrack;
    opacityTrack.property = "opacity";
    opacityTrack.keys = {{0.0, 100.0, "easeInOut"}, {1.0, 20.0, "linear"}};
    anim.tracks.push_back(opacityTrack);

    REQUIRE(nodeAnimationActive(anim));
    REQUIRE(nodeAnimationHasTrack(anim, "x"));
    REQUIRE(nodeAnimationHasTrack(anim, "opacity"));
    REQUIRE_FALSE(nodeAnimationHasTrack(anim, "y"));
    REQUIRE_FALSE(nodeAnimationHasTrack(NodeAnimation{}, "x"));
    REQUIRE(nodeAnimationIsProperty("scale"));
    REQUIRE_FALSE(nodeAnimationIsProperty("fill"));
    REQUIRE_FALSE(nodeAnimationIsProperty("color"));
    REQUIRE(nodeAnimationDefaultValue("scale") == Catch::Approx(100.0));
    REQUIRE(nodeAnimationDefaultValue("x") == Catch::Approx(0.0));

    const NodeTypeSpec* spec = findNodeType("animation_transform");
    REQUIRE(spec != nullptr);
    const json defaults = defaultParams(*spec);
    REQUIRE(defaults["pos_x"].get<float>() == Catch::Approx(0.0f));
    REQUIRE(defaults["pos_y"].get<float>() == Catch::Approx(0.0f));
    REQUIRE(defaults["scale"].get<float>() == Catch::Approx(100.0f));
    REQUIRE(defaults["rotation"].get<float>() == Catch::Approx(0.0f));
    REQUIRE(defaults["opacity"].get<float>() == Catch::Approx(1.0f));
    REQUIRE(spec->inputs.size() == 6); // in + five float sliders
    NodeGraph transformGraph;
    NodeGraphNode flatNode;
    flatNode.id = 1;
    flatNode.type = "animation_transform";
    flatNode.params = defaults;
    transformGraph.nodes = {flatNode};
    REQUIRE(nodeGraphIsStatic(transformGraph));
    transformGraph.nodes[0].data = json{{"animation", nodeAnimationToJson(anim)}};
    REQUIRE_FALSE(nodeGraphIsStatic(transformGraph));

    const json encoded = nodeAnimationToJson(anim);
    const NodeAnimation decoded = nodeAnimationFromJson(encoded);
    REQUIRE(decoded.duration == Catch::Approx(2.0));
    REQUIRE(decoded.loop);
    REQUIRE(decoded.tracks.size() == 3);
    REQUIRE(nodeAnimationToJson(decoded) == encoded);

    NodeAnimationValues values = evaluateNodeAnimation(anim, 0.0);
    REQUIRE(values.x == Catch::Approx(0.0));
    REQUIRE(values.scale == Catch::Approx(100.0));
    REQUIRE(values.opacity == Catch::Approx(100.0));

    values = evaluateNodeAnimation(anim, 0.5);
    REQUIRE(values.x == Catch::Approx(25.0));
    REQUIRE(values.rotation == Catch::Approx(0.0)); // hold segment
    REQUIRE(values.opacity < 100.0);
    REQUIRE(values.opacity > 20.0);

    values = evaluateNodeAnimation(anim, 1.5); // after last key: hold final values
    REQUIRE(values.x == Catch::Approx(50.0));
    REQUIRE(values.rotation == Catch::Approx(90.0));
    REQUIRE(values.opacity == Catch::Approx(20.0));

    values = evaluateNodeAnimation(anim, 2.5); // one loop wrap + 0.5
    REQUIRE(values.x == Catch::Approx(25.0));

    NodeAnimation once = anim;
    once.loop = false;
    values = evaluateNodeAnimation(once, 99.0);
    REQUIRE(values.x == Catch::Approx(50.0));

    NodeAnimation empty;
    REQUIRE_FALSE(nodeAnimationActive(empty));
    REQUIRE(nodeAnimationToJson(empty).empty());
    values = evaluateNodeAnimation(empty, 1.0);
    REQUIRE(values.x == Catch::Approx(0.0));
    REQUIRE(values.scale == Catch::Approx(100.0));
}

TEST_CASE("Dashboard configuration serializes, normalizes and maps controls") {
    DashboardConfig config;
    REQUIRE(config.layouts.size() == 1);
    REQUIRE(config.activeLayout() != nullptr);
    REQUIRE(config.active_layout == 1);

    DashboardLayout& layout = config.layouts.front();
    layout.name = "Live";
    DashboardControl rotary;
    rotary.id = 10;
    rotary.type = DashboardControlType::Rotary;
    rotary.label = "Group Morph";
    rotary.value = 0.25f;
    rotary.hide_label = true;
    rotary.bindings = {{"layer.0.opacity", 0.0f, 100.0f, "linear"},
                       {"clip.0.0.pos_x", -50.0f, 50.0f, "ease_in"}};
    rotary.midi = DashboardMidiMapping{true, "Controller A", 0, "cc", 7, false};
    DashboardControl button;
    button.id = 11;
    button.type = DashboardControlType::MatrixButton;
    button.label = "Combo";
    button.rows = 2;
    button.cols = 4;
    button.cells.resize(8);
    button.cells[0].label = "Intro";
    button.cells[0].actions = {{0, 0, 42}, {1, 3, 77}};
    button.cells[5].label = "Drop";
    button.cells[5].actions = {{2, 1, 99}};
    button.midi = DashboardMidiMapping{true, "", -1, "note", 60, false};
    DashboardControl piano;
    piano.id = 12;
    piano.type = DashboardControlType::Piano;
    piano.piano.start_note = 60;
    piano.piano.octaves = 2;
    piano.piano.channel = 1;
    DashboardControl text;
    text.id = 13;
    text.type = DashboardControlType::Text;
    text.text = "Scene Title";
    text.font_size = 36.0f;
    text.text_align = "center";
    text.bold = true;
    text.color = "#FFCC00";
    layout.controls = {rotary, button, piano, text};
    normalizeDashboardConfig(config);

    const json encoded = dashboardConfigToJson(config);
    const DashboardConfig decoded = dashboardConfigFromJson(encoded);
    REQUIRE(decoded == config);
    REQUIRE(dashboardConfigToJson(decoded) == encoded);
    REQUIRE(decoded.layouts[0].controls[1].rows == 2);
    REQUIRE(decoded.layouts[0].controls[1].cols == 4);
    REQUIRE(decoded.layouts[0].controls[1].cells.size() == 8);
    REQUIRE(decoded.layouts[0].controls[1].cells[0].label == "Intro");
    REQUIRE(decoded.layouts[0].controls[1].cells[5].label == "Drop");
    REQUIRE(decoded.layouts[0].controls[1].cells[5].actions.size() == 1);
    REQUIRE(decoded.layouts[0].controls[0].cells.size() == 1);
    REQUIRE(decoded.layouts[0].controls[0].cells[0].bindings.size() == 2);
    REQUIRE(decoded.layouts[0].controls[0].hide_label);
    const DashboardControl& textOut = decoded.layouts[0].controls[3];
    REQUIRE(textOut.type == DashboardControlType::Text);
    REQUIRE(textOut.text == "Scene Title");
    REQUIRE(textOut.font_size == Catch::Approx(36.0f));
    REQUIRE(textOut.text_align == "center");
    REQUIRE(textOut.bold);
    REQUIRE(textOut.color == "#FFCC00");

    // Missing / broken data repairs to a valid default layout and unique ids.
    DashboardConfig broken = dashboardConfigFromJson(json::object());
    REQUIRE(broken.layouts.size() == 1);
    REQUIRE(broken.active_layout == broken.layouts.front().id);
    REQUIRE(broken.layouts.front().controls.empty());
    json messy = encoded;
    messy["active_layout"] = 999;
    messy["layouts"][0]["controls"][0]["id"] = 0;
    messy["layouts"][0]["controls"][1]["midi"]["number"] = 300;
    messy["layouts"][0]["controls"][1]["cells"][0]["actions"][0]["layer"] = -4;
    const DashboardConfig repaired = dashboardConfigFromJson(messy);
    REQUIRE(repaired.active_layout == repaired.layouts.front().id);
    REQUIRE(repaired.layouts.front().controls[0].id != 0);
    REQUIRE(repaired.layouts.front().controls[1].midi.number == 127);
    REQUIRE(repaired.layouts.front().controls[1].cells[0].actions[0].layer == 0);
    REQUIRE(repaired.layouts.front().controls[0].id !=
            repaired.layouts.front().controls[1].id);

    // Legacy single-button "actions" migrate into cell 0 of a 1x1 matrix.
    const json legacyMatrix = json{
        {"id", 20}, {"type", "matrix_button"}, {"label", "Old"},
        {"actions", json::array({json{{"layer", 1}, {"column", 2}, {"clip_id", 7}}})}};
    const json legacyWrap = json{
        {"layouts", json::array({json{{"id", 1},
                                      {"name", "Legacy"},
                                      {"controls", json::array({legacyMatrix})}}})},
        {"active_layout", 1}};
    const DashboardConfig legacyParsed = dashboardConfigFromJson(legacyWrap);
    const DashboardControl& migratedButton = legacyParsed.layouts[0].controls[0];
    REQUIRE(migratedButton.rows == 1);
    REQUIRE(migratedButton.cols == 1);
    REQUIRE(migratedButton.cells.size() == 1);
    REQUIRE(migratedButton.cells[0].actions.size() == 1);
    REQUIRE(migratedButton.cells[0].actions[0].column == 2);
    // Resizing rows/cols normalizes the cell count to rows * cols.
    DashboardConfig resized = config;
    resized.layouts[0].controls[1].rows = 3;
    resized.layouts[0].controls[1].cols = 3;
    normalizeDashboardConfig(resized);
    REQUIRE(resized.layouts[0].controls[1].cells.size() == 9);

    // Rotary/Fader grids also carry per-cell value, bindings, MIDI and label.
    DashboardConfig knobGrid;
    DashboardControl bank;
    bank.id = 30;
    bank.type = DashboardControlType::Rotary;
    bank.label = "Knob Bank";
    bank.rows = 2;
    bank.cols = 3;
    bank.cells.resize(6);
    bank.cells[0].label = "Cutoff";
    bank.cells[0].value = 0.4f;
    bank.cells[0].midi = DashboardMidiMapping{true, "", 0, "cc", 74, false};
    bank.cells[0].bindings = {{"layer.0.opacity", 0.0f, 1.0f, "linear"}};
    bank.cells[4].label = "Resonance";
    bank.cells[4].value = 0.9f;
    bank.cells[4].bindings = {{"clip.0.0.opacity", 0.2f, 0.8f, "ease_in"}};
    knobGrid.layouts[0].controls.push_back(bank);
    normalizeDashboardConfig(knobGrid);
    const DashboardConfig knobRound = dashboardConfigFromJson(dashboardConfigToJson(knobGrid));
    REQUIRE(knobRound == knobGrid);
    const DashboardControl& bankOut = knobRound.layouts[0].controls[0];
    REQUIRE(bankOut.rows == 2);
    REQUIRE(bankOut.cols == 3);
    REQUIRE(bankOut.cells.size() == 6);
    REQUIRE(bankOut.cells[0].label == "Cutoff");
    REQUIRE(bankOut.cells[0].value == Catch::Approx(0.4f));
    REQUIRE(bankOut.cells[0].midi.number == 74);
    REQUIRE(bankOut.cells[0].bindings.size() == 1);
    REQUIRE(bankOut.cells[4].label == "Resonance");
    REQUIRE(bankOut.cells[4].value == Catch::Approx(0.9f));
    REQUIRE(bankOut.cells[4].bindings.size() == 1);
    REQUIRE(bankOut.cells[4].bindings[0].curve == "ease_in");

    // MIDI matching honors enabled, channel, kind, number and device.
    REQUIRE(dashboardMidiMatches(rotary.midi, 0, "cc", 7, "Controller A"));
    REQUIRE_FALSE(dashboardMidiMatches(rotary.midi, 1, "cc", 7, "Controller A"));
    REQUIRE_FALSE(dashboardMidiMatches(rotary.midi, 0, "note", 7, "Controller A"));
    REQUIRE_FALSE(dashboardMidiMatches(rotary.midi, 0, "cc", 8, "Controller A"));
    REQUIRE_FALSE(dashboardMidiMatches(rotary.midi, 0, "cc", 7, "Other"));
    REQUIRE(dashboardMidiMatches(button.midi, 5, "note", 60, "Anything"));

    // Group slider per-binding range + curve mapping.
    REQUIRE(dashboardMapBinding(rotary.bindings[0], 0.5f) == Catch::Approx(50.0f));
    REQUIRE(dashboardMapBinding(rotary.bindings[1], 0.5f) == Catch::Approx(-25.0f));
    REQUIRE(dashboardApplyCurve(0.5f, "ease_out") == Catch::Approx(0.75f));
    REQUIRE(dashboardApplyCurve(2.0f, "linear") == Catch::Approx(1.0f));
}

TEST_CASE("Dashboard VST Audio FX parameter target format round-trips") {
    const std::string target = dashboardVstAudioFxParamTarget(2, 1090519040u);
    REQUIRE(target == "comp.audiofx.2.param.1090519040");
    int fxIndex = -1;
    uint32_t paramId = 0;
    REQUIRE(parseDashboardVstAudioFxParamTarget(target, fxIndex, paramId));
    REQUIRE(fxIndex == 2);
    REQUIRE(paramId == 1090519040u);

    REQUIRE_FALSE(parseDashboardVstAudioFxParamTarget("comp.audiofx", fxIndex, paramId));
    REQUIRE_FALSE(parseDashboardVstAudioFxParamTarget("comp.audiofx.-1.param.4", fxIndex, paramId));
    REQUIRE_FALSE(parseDashboardVstAudioFxParamTarget("comp.audiofx.0.param.x", fxIndex, paramId));
    REQUIRE_FALSE(parseDashboardVstAudioFxParamTarget("comp.audiofx.0.param.4294967296", fxIndex, paramId));
    REQUIRE_FALSE(parseDashboardVstAudioFxParamTarget("comp.audiofx.0.param.4.extra", fxIndex, paramId));
}

TEST_CASE("Composition round-trips the dashboard panel configuration") {
    Composition comp = Composition::create_default();
    DashboardControl control;
    control.id = 5;
    control.type = DashboardControlType::FaderY;
    control.label = "Master";
    control.bindings = {{"comp.master", 0.0f, 1.0f, "linear"}};
    comp.dashboard_panel.layouts[0].controls.push_back(control);
    comp.dashboard_panel.active_layout = comp.dashboard_panel.layouts[0].id;
    normalizeDashboardConfig(comp.dashboard_panel);

    json encoded;
    to_json(encoded, comp);
    REQUIRE(encoded.contains("dashboard_panel"));
    Composition decoded;
    from_json(encoded, decoded);
    REQUIRE(decoded.dashboard_panel == comp.dashboard_panel);
    REQUIRE(decoded.dashboard_panel.layouts[0].controls[0].label == "Master");
}

TEST_CASE("Blend node exposes a mask input and procedural mask defaults") {
    const NodeTypeSpec* spec = findNodeType("blend");
    REQUIRE(spec != nullptr);
    bool hasMaskPort = false;
    for (const NodePortSpec& port : spec->inputs)
        if (port.name == "mask" && port.type == NodePortType::Texture) hasMaskPort = true;
    REQUIRE(hasMaskPort);

    const json defaults = defaultParams(*spec);
    REQUIRE(defaults["mask_scope"].get<std::string>() == "output");
    REQUIRE(defaults["mask_shape"].get<std::string>() == "none");
    REQUIRE(defaults["mask_x"].get<float>() == Catch::Approx(0.0f));
    REQUIRE(defaults["mask_y"].get<float>() == Catch::Approx(0.0f));
    REQUIRE(defaults["mask_size"].get<float>() == Catch::Approx(50.0f));
    REQUIRE(defaults["mask_feather"].get<float>() == Catch::Approx(20.0f));
    REQUIRE(defaults["mask_invert"].get<bool>() == false);
    REQUIRE(defaults["mask_channel"].get<std::string>() == "auto");
    REQUIRE(defaults["mask_fit"].get<std::string>() == "stretch");
    for (const NodeParamSpec& param : spec->params) {
        if (param.key == "mask_channel") {
            REQUIRE(param.choices.size() == 3);
            REQUIRE(param.choices[0] == "auto");
            REQUIRE(param.choices[1] == "luma");
            REQUIRE(param.choices[2] == "alpha");
        }
    }

    // Legacy pre-mask-scope Blend nodes migrate to the auto channel.
    NodeGraph legacy;
    legacy.nodes.push_back(NodeGraphNode{1, "blend", 0.0f, 382.0f, 0.0f, 0.0f,
                                         json{{"mask_channel", "luma"}}, json::object()});
    const NodeGraph upgraded = NodeGraph::fromJson(legacy.toJson());
    REQUIRE(upgraded.nodes[0].params["mask_channel"].get<std::string>() == "auto");
}

TEST_CASE("clip geometry overload matches the clip-based rect") {
    Clip clip;
    clip.pos_x = 12.5f;
    clip.pos_y = -7.0f;
    clip.scale_x = 125.0f;
    clip.scale_y = 80.0f;
    clip.rotation_z = 33.0f;
    clip.width = 640;
    clip.height = 0;
    clip.resize_mode = 0;

    ClipGeometry geometry;
    geometry.pos_x = clip.pos_x;
    geometry.pos_y = clip.pos_y;
    geometry.scale_x = clip.scale_x;
    geometry.scale_y = clip.scale_y;
    geometry.rotation_z = clip.rotation_z;
    geometry.width = clip.width;
    geometry.height = clip.height;
    geometry.resize_mode = clip.resize_mode;

    const TransformRect fromClip = clipItemRect(clip, 1920.0f, 1080.0f, 1280.0f, 720.0f);
    const TransformRect fromGeometry =
        clipItemRect(geometry, 1920.0f, 1080.0f, 1280.0f, 720.0f);
    REQUIRE(fromClip.cx == Catch::Approx(fromGeometry.cx));
    REQUIRE(fromClip.cy == Catch::Approx(fromGeometry.cy));
    REQUIRE(fromClip.w == Catch::Approx(fromGeometry.w));
    REQUIRE(fromClip.h == Catch::Approx(fromGeometry.h));
    REQUIRE(fromClip.rotation == Catch::Approx(fromGeometry.rotation));

    float clipW = 0.0f, clipH = 0.0f, geomW = 0.0f, geomH = 0.0f;
    clipBaseSize(clip, 1920.0f, 1080.0f, 1280.0f, 720.0f, clipW, clipH);
    clipBaseSize(geometry, 1920.0f, 1080.0f, 1280.0f, 720.0f, geomW, geomH);
    REQUIRE(clipW == Catch::Approx(geomW));
    REQUIRE(clipH == Catch::Approx(geomH));
}

TEST_CASE("effect catalogue is consistent") {
    const auto& specs = effectSpecs();
    REQUIRE(specs.size() >= 6);
    std::set<std::string> kinds;
    for (const EffectSpec& spec : specs) {
        REQUIRE(kinds.insert(spec.kind).second);
        REQUIRE(!spec.label.empty());
        REQUIRE(!spec.category.empty());
        std::set<std::string> keys;
        for (const EffectParamSpec& param : spec.params) {
            REQUIRE(keys.insert(param.key).second);
            REQUIRE(param.minimum <= param.default_value);
            REQUIRE(param.default_value <= param.maximum);
            REQUIRE(param.minimum < param.maximum);
        }
        std::set<std::string> presetIds;
        for (const EffectPresetSpec& preset : spec.presets) {
            REQUIRE(presetIds.insert(preset.id).second);
            for (const auto& [key, value] : preset.values) {
                INFO("effect " << spec.kind << " preset " << preset.id << " key " << key);
                REQUIRE(keys.count(key) == 1);
                const EffectParamSpec* found = nullptr;
                for (const EffectParamSpec& param : spec.params)
                    if (param.key == key) found = &param;
                REQUIRE(found != nullptr);
                REQUIRE(found->minimum <= value);
                REQUIRE(value <= found->maximum);
            }
        }
    }
    REQUIRE(findEffectSpec("blur") != nullptr);
    REQUIRE(findEffectSpec("nope") == nullptr);
}

TEST_CASE("effect instances start from defaults or a preset and round-trip") {
    const EffectSpec* blur = findEffectSpec("blur");
    REQUIRE(blur != nullptr);
    const Effect plain = makeEffect(*blur);
    REQUIRE(plain.kind == "blur");
    REQUIRE(plain.enabled);
    REQUIRE(plain.mix.value == 1.0f);
    REQUIRE(plain.params.at("radius").value == 8.0f);

    const Effect wide = makeEffect(*blur, "wide");
    REQUIRE(wide.params.at("radius").value == 24.0f);

    const json encoded = wide;
    const Effect decoded = encoded.get<Effect>();
    REQUIRE(decoded.kind == "blur");
    REQUIRE(decoded.params.at("radius").value == 24.0f);
    REQUIRE(decoded.mix.value == 1.0f);

    Clip clip;
    clip.name = "With effects";
    clip.effects.push_back(wide);
    Effect contrast = makeEffect(*findEffectSpec("bright_contrast"), "mono");
    contrast.enabled = false;
    clip.effects.push_back(contrast);
    const json clipJson = clip;
    REQUIRE(clipJson["effects"].size() == 2);
    const Clip back = clipJson.get<Clip>();
    REQUIRE(back.effects.size() == 2);
    REQUIRE(back.effects[0].kind == "blur");
    REQUIRE_FALSE(back.effects[1].enabled);
}

TEST_CASE("mask effect keeps its mask file through serialization") {
    const EffectSpec* mask = findEffectSpec("mask");
    REQUIRE(mask != nullptr);
    REQUIRE(mask->category == "Mask");
    REQUIRE(mask->params.size() == 8);

    Effect svg = makeEffect(*mask, "svg_image");
    REQUIRE(svg.params.at("shape").value == 0.0f);
    svg.mask_path = "C:/masks/star.svg";
    const json encoded = svg;
    REQUIRE(encoded["mask_path"] == "C:/masks/star.svg");
    const Effect back = encoded.get<Effect>();
    REQUIRE(back == svg);
    REQUIRE(back.mask_path == "C:/masks/star.svg");

    // Effects without a mask file keep the old JSON shape (no empty mask_path key).
    Effect circle = makeEffect(*mask, "circle");
    REQUIRE(circle.params.at("shape").value == 1.0f);
    REQUIRE(circle.params.at("feather").value == 20.0f);
    const json plainJson = circle;
    REQUIRE_FALSE(plainJson.contains("mask_path"));
    const Effect plainBack = plainJson.get<Effect>();
    REQUIRE(plainBack.mask_path.empty());

    // The invert preset flips the default circle without replacing its shape.
    const Effect inverted = makeEffect(*mask, "invert");
    REQUIRE(inverted.params.at("shape").value == 1.0f);
    REQUIRE(inverted.params.at("invert").value == 1.0f);
}

TEST_CASE("effect collapsed is UI-only state") {
    const EffectSpec* blur = findEffectSpec("blur");
    REQUIRE(blur != nullptr);
    const Effect a = makeEffect(*blur);
    Effect b = a;
    b.collapsed = true;
    // Collapsing a card comes from the inspector UI: it must not affect equality or
    // serialization, so undo/project comparisons ignore it.
    REQUIRE(a == b);
    REQUIRE(json(a) == json(b));
    REQUIRE_FALSE(json(b).contains("collapsed"));
    REQUIRE_FALSE(json(b).get<Effect>().collapsed);
    REQUIRE(a.is_default() == b.is_default());
}

TEST_CASE("drop_shadow effect and node are registered") {
    const EffectSpec* shadow = findEffectSpec("drop_shadow");
    REQUIRE(shadow != nullptr);
    REQUIRE(shadow->label == "Drop Shadow");
    REQUIRE(shadow->category == "Stylize");
    REQUIRE(shadow->params.size() == 7);
    const Effect soft = makeEffect(*shadow, "soft_black");
    REQUIRE(soft.params.at("offset_x").value == 3.0f);
    REQUIRE(soft.params.at("opacity").value == 0.65f);
    const Effect glow = makeEffect(*shadow, "neon_cyan");
    REQUIRE(glow.params.at("red").value == Catch::Approx(0.20f));
    REQUIRE(glow.params.at("blue").value == 1.0f);
    const Effect hard = makeEffect(*shadow, "hard_offset");
    REQUIRE(hard.params.at("blur").value == 0.0f);

    const NodeTypeSpec* node = findNodeType("drop_shadow");
    REQUIRE(node != nullptr);
    REQUIRE(node->domain == NodeDomain::Visual);
    REQUIRE(node->category == NodeCategory::VisualEffect);
    REQUIRE(node->inputs.size() >= 1);
    REQUIRE(node->inputs[0].name == "in");
    REQUIRE(node->inputs[0].type == NodePortType::Texture);
    REQUIRE(node->outputs.size() == 1);
    REQUIRE(node->outputs[0].type == NodePortType::Texture);
    REQUIRE(node->params.size() == 8); // 7 shadow params + generic Alpha
    // Float params are also exposed as modulation inputs on visual nodes.
    bool hasBlurInput = false;
    for (const NodePortSpec& port : node->inputs)
        if (port.name == "blur" && port.type == NodePortType::Float) hasBlurInput = true;
    REQUIRE(hasBlurInput);

    NodeGraph graph;
    auto add = [&](uint32_t id, const char* type) {
        NodeGraphNode n;
        n.id = id;
        n.type = type;
        if (const NodeTypeSpec* s = findNodeType(type)) n.params = defaultParams(*s);
        graph.nodes.push_back(n);
    };
    add(1, "solid");
    add(2, "drop_shadow");
    add(3, "output");
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 3, "in"}};
    CompiledGraph compiled;
    std::string err;
    REQUIRE(compileNodeGraph(graph, compiled, &err));
    REQUIRE(err.empty());
    REQUIRE(nodeGraphIsStatic(graph));
}

TEST_CASE("node temporal dependency classification drives per-node caching") {
    auto nodeOf = [](const char* type) {
        NodeGraphNode node;
        node.id = 1;
        node.type = type;
        if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
        return node;
    };

    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(nodeOf("solid")));
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(nodeOf("blend")));
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(nodeOf("transform")));
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(nodeOf("drop_shadow")));
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(nodeOf("output")));

    NodeGraphNode pattern = nodeOf("pattern");
    REQUIRE(pattern.params.contains("speed"));
    pattern.params["speed"] = 0.0f;
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(pattern));
    pattern.params["speed"] = 0.5f;
    REQUIRE(nodeIsDirectlyTimeDependent(pattern));

    NodeGraphNode noise = nodeOf("noise");
    noise.params["speed"] = 0.0f;
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(noise));
    noise.params["speed"] = 0.2f;
    REQUIRE(nodeIsDirectlyTimeDependent(noise));

    NodeGraphNode text = nodeOf("text");
    text.params["motion"] = "none";
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(text));
    text.params["motion"] = "wave";
    REQUIRE(nodeIsDirectlyTimeDependent(text));

    NodeGraphNode cube = nodeOf("hypercube");
    cube.params["speed"] = 0.0f;
    cube.params["bpm_sync"] = false;
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(cube));
    cube.params["bpm_sync"] = true;
    REQUIRE(nodeIsDirectlyTimeDependent(cube));
    cube.params["bpm_sync"] = false;
    cube.params["speed"] = 0.4f;
    REQUIRE(nodeIsDirectlyTimeDependent(cube));

    // Audio-domain nodes are never visual-cacheable, and active keyframes invalidate.
    REQUIRE(nodeIsDirectlyTimeDependent(nodeOf("strobe")));
    REQUIRE(nodeIsDirectlyTimeDependent(nodeOf("lfo")));
    REQUIRE(nodeIsDirectlyTimeDependent(nodeOf("timer")));
    NodeGraphNode animated = nodeOf("animation_transform");
    REQUIRE_FALSE(nodeIsDirectlyTimeDependent(animated));
    animated.data = json::object();
    json animation = json::object();
    animation["duration"] = 2.0;
    animation["loop"] = true;
    animation["tracks"] = json::object();
    animation["tracks"]["x"] = json::array(
        {{{"time", 0.0}, {"value", 0.0}, {"easing", "linear"}},
         {{"time", 1.0}, {"value", 100.0}, {"easing", "linear"}}});
    animated.data["animation"] = animation;
    REQUIRE(nodeIsDirectlyTimeDependent(animated));
}

TEST_CASE("clip effects before the transform round-trip and stay clamped") {
    Clip clip;
    clip.effects.push_back(makeEffect(*findEffectSpec("mask")));
    clip.effects.push_back(makeEffect(*findEffectSpec("drop_shadow")));
    // Legacy default: transform runs first, effects after it.
    REQUIRE(clip.pre_transform_count == 0);
    REQUIRE(clipPreTransformCount(clip) == 0);
    const json plain = clip;
    REQUIRE_FALSE(plain.contains("pre_transform_count"));

    clip.pre_transform_count = 1;
    REQUIRE(clipPreTransformCount(clip) == 1);
    const json encoded = clip;
    REQUIRE(encoded["pre_transform_count"] == 1);
    const Clip decoded = encoded.get<Clip>();
    REQUIRE(decoded.pre_transform_count == 1);
    REQUIRE(decoded.effects.size() == 2);
    REQUIRE(decoded.effects[0].kind == "mask");
    REQUIRE(decoded.effects[1].kind == "drop_shadow");

    // Out-of-range values are clamped both in the helper and on load.
    json tooLarge = encoded;
    tooLarge["pre_transform_count"] = 99;
    REQUIRE(tooLarge.get<Clip>().pre_transform_count == 2);
    Clip over = clip;
    over.pre_transform_count = 99;
    REQUIRE(clipPreTransformCount(over) == 2);
    over.pre_transform_count = -3;
    REQUIRE(clipPreTransformCount(over) == 0);
    // Without effects there is nothing to put in front of the transform.
    Clip noEffects;
    noEffects.pre_transform_count = 3;
    REQUIRE(clipPreTransformCount(noEffects) == 0);
    REQUIRE_FALSE(json(noEffects).contains("pre_transform_count"));
}

TEST_CASE("internal sources follow the composition resolution") {
    const char* following[] = {"rona_nodes", "rona_text", "browser_source", "color_source"};
    for (const char* id : following) REQUIRE(sourceFollowsCanvas(id));
    REQUIRE_FALSE(sourceFollowsCanvas("ffmpeg_source"));
    REQUIRE_FALSE(sourceFollowsCanvas("image_source"));

    json source{{"id", "rona_nodes"}, {"settings", json{{"width", 1280}, {"height", 720}}}};
    REQUIRE(applyCanvasSize(source, 1920, 1080));
    REQUIRE(source["settings"]["width"] == 1920);
    REQUIRE(source["settings"]["height"] == 1080);
    REQUIRE_FALSE(applyCanvasSize(source, 1920, 1080));

    Clip clip;
    clip.source = json{{"id", "browser_source"}, {"settings", json::object()}};
    REQUIRE(applyCanvasSize(clip, 1080, 1920));
    REQUIRE(clip.source["settings"]["width"] == 1080);
    REQUIRE(clip.source["settings"]["height"] == 1920);

    // Media keeps its own pixel size: the transform fits it to the canvas instead.
    Clip media;
    media.source = json{{"id", "ffmpeg_source"}, {"settings", json{{"width", 640}}}};
    REQUIRE_FALSE(applyCanvasSize(media, 1920, 1080));
    REQUIRE(media.source["settings"]["width"] == 640);
    REQUIRE_FALSE(media.source["settings"].contains("height"));
}

TEST_CASE("source families describe valid, unique node generators") {
    const auto& families = sourceFamilies();
    REQUIRE(families.size() >= 8);
    std::set<std::string> familyIds;
    for (const SourceFamily& family : families) {
        REQUIRE(familyIds.insert(family.id).second);
        REQUIRE(!family.name.empty());
        const NodeTypeSpec* spec = findNodeType(family.generator);
        REQUIRE(spec != nullptr);
        REQUIRE((spec->domain == NodeDomain::Visual || spec->domain == NodeDomain::Audio));

        // Every preset key must exist on the generator, otherwise the slider/renderer
        // silently ignores it. This catches typos in the catalogue.
        std::set<std::string> paramKeys;
        for (const NodeParamSpec& param : spec->params) paramKeys.insert(param.key);
        std::set<std::string> presetIds;
        for (const SourceFamilyPreset& preset : family.presets) {
            REQUIRE(presetIds.insert(preset.id).second);
            REQUIRE(!preset.name.empty());
            for (const auto& [key, value] : preset.params.items()) {
                INFO("family " << family.id << " preset " << preset.id << " key " << key);
                REQUIRE(paramKeys.count(key) == 1);
            }
        }
    }
}

TEST_CASE("Pop-art batch 1 nodes, presets and composite graphs are wired correctly") {
    const NodeTypeSpec* pop = findNodeType("pop_pattern");
    REQUIRE(pop != nullptr);
    CHECK(pop->category == NodeCategory::VisualSource);
    CHECK_FALSE(pop->hidden);
    REQUIRE_FALSE(pop->outputs.empty());
    CHECK(pop->outputs.front().type == NodePortType::Texture);
    bool hasComicSunburst = false;
    for (const NodeParamSpec& p : pop->params) {
        if (p.key == "mode") {
            for (const std::string& c : p.choices) {
                if (c == "comic_sunburst") hasComicSunburst = true;
                CHECK((c == "comic_sunburst" || c == "seigaiha_waves" ||
                       c == "hazard_stripes" || c == "radial_city_bokeh" ||
                       c == "warped_op_grid"));
            }
        }
    }
    CHECK(hasComicSunburst);

    const NodeTypeSpec* ink = findNodeType("comic_ink");
    REQUIRE(ink != nullptr);
    CHECK(ink->category == NodeCategory::VisualEffect);
    CHECK_FALSE(ink->hidden);
    bool hasInPort = false;
    for (const NodePortSpec& p : ink->inputs)
        if (p.name == "in" && p.type == NodePortType::Texture) hasInPort = true;
    CHECK(hasInPort);

    const NodeTypeSpec* mb = findNodeType("metaballs");
    REQUIRE(mb != nullptr);
    bool hasStyle = false;
    for (const NodeParamSpec& p : mb->params)
        if (p.key == "style") {
            hasStyle = true;
            CHECK(p.choices.size() == 4);
        }
    CHECK(hasStyle);

    const SourceFamily* popFam = findSourceFamily("pop_pattern");
    REQUIRE(popFam != nullptr);
    CHECK(popFam->generator == "pop_pattern");
    REQUIRE(popFam->presets.size() >= 5);
    for (const SourceFamilyPreset& p : popFam->presets) {
        const json settings = familySettings(*popFam, p.id, 120.0, 1280, 720);
        const NodeGraph g = NodeGraph::fromJson(settings["graph"]);
        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(g, compiled, &err));
        CHECK(err.empty());
    }

    const SourceFamily* spider = findSourceFamily("spider_verse_portal");
    REQUIRE(spider != nullptr);
    REQUIRE(spider->presets.size() >= 2);
    for (const SourceFamilyPreset& p : spider->presets) {
        const json settings = familySettings(*spider, p.id, 120.0, 1280, 720);
        const NodeGraph g = NodeGraph::fromJson(settings["graph"]);
        bool hasPop = false, hasInk = false;
        for (const NodeGraphNode& n : g.nodes) {
            if (n.type == "pop_pattern") hasPop = true;
            if (n.type == "comic_ink") hasInk = true;
        }
        CHECK(hasPop);
        CHECK(hasInk);
        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(g, compiled, &err));
        CHECK(err.empty());
        CHECK_FALSE(nodeGraphIsStatic(g));
    }

    const SourceFamily* acid = findSourceFamily("acid_chrome");
    REQUIRE(acid != nullptr);
    REQUIRE(acid->presets.size() >= 2);
    for (const SourceFamilyPreset& p : acid->presets) {
        const json settings = familySettings(*acid, p.id, 120.0, 1280, 720);
        const NodeGraph g = NodeGraph::fromJson(settings["graph"]);
        bool hasHazard = false, hasBlobs = false;
        for (const NodeGraphNode& n : g.nodes) {
            if (n.type == "pop_pattern" &&
                n.params.value("mode", std::string()) == "hazard_stripes")
                hasHazard = true;
            if (n.type == "metaballs") hasBlobs = true;
        }
        CHECK(hasHazard);
        CHECK(hasBlobs);
        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(g, compiled, &err));
        CHECK(err.empty());
        CHECK_FALSE(nodeGraphIsStatic(g));
    }
}

TEST_CASE("Pop Pattern renders all modes and swaps palette slots to texture inputs") {
    using rona::visual::PopPatternStyle;
    using rona::visual::paintPopPattern;

    // The spec exposes three optional Texture ports and a solid/texture switch per slot.
    const NodeTypeSpec* pop = findNodeType("pop_pattern");
    REQUIRE(pop != nullptr);
    std::set<std::string> texPorts;
    for (const NodePortSpec& p : pop->inputs)
        if (p.type == NodePortType::Texture) texPorts.insert(p.name);
    CHECK(texPorts.count("color_a_tex") == 1);
    CHECK(texPorts.count("color_b_tex") == 1);
    CHECK(texPorts.count("color_c_tex") == 1);
    std::set<std::string> modeParams;
    for (const NodeParamSpec& p : pop->params) {
        if (p.key == "color_a_mode" || p.key == "color_b_mode" || p.key == "color_c_mode") {
            modeParams.insert(p.key);
            REQUIRE(p.choices.size() == 2);
            CHECK(p.choices[0] == "solid");
            CHECK(p.choices[1] == "texture");
        }
    }
    CHECK(modeParams.size() == 3);

    auto render = [](const PopPatternStyle& style, double time) {
        QImage img(480, 270, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        QPainter painter(&img);
        paintPopPattern(painter, img.width(), img.height(), time, style);
        painter.end();
        return img;
    };
    auto stats = [](const QImage& img, int* distinct, int* nonBlack) {
        std::set<QRgb> colors;
        int lit = 0;
        for (int y = 0; y < img.height(); y += 2) {
            const QRgb* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); x += 2) {
                const QRgb px = scan[x];
                colors.insert(px & 0xFFFFFF);
                if ((qRed(px) + qGreen(px) + qBlue(px)) > 24) ++lit;
            }
        }
        *distinct = static_cast<int>(colors.size());
        *nonBlack = lit;
    };

    const char* modes[] = {"comic_sunburst", "seigaiha_waves", "hazard_stripes",
                           "radial_city_bokeh", "warped_op_grid"};
    for (const char* mode : modes) {
        INFO("mode " << mode);
        PopPatternStyle style;
        style.mode = QString::fromLatin1(mode);
        style.colorA = QColor("#FFE600");
        style.colorB = QColor("#FF2E93");
        style.colorC = QColor("#2B6BFF");
        style.ink = QColor("#0A0A0C");
        style.background = QColor("#101018");
        style.density = 14.0;
        style.speed = 0.4;
        const QImage img = render(style, 1.25);
        int distinct = 0, lit = 0;
        stats(img, &distinct, &lit);
        CHECK(distinct >= 3);
        CHECK(lit > 500);

        // Animation advances the frame (except pure background) and seed changes layout.
        const QImage later = render(style, 2.75);
        CHECK(later != img);

        if (const char* dir = std::getenv("RONA_POP_PREVIEW_DIR")) {
            const QString path = QString::fromLocal8Bit(dir) + "/pop_" +
                                 QString::fromLatin1(mode) + ".png";
            CHECK(img.save(path));
        }
    }

    // Texture-fed palette: the primary slot samples a colourful texture instead of yellow.
    QImage tex(32, 32, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < tex.height(); ++y)
        for (int x = 0; x < tex.width(); ++x)
            tex.setPixel(x, y, qRgba((x * 255) / 31, (y * 255) / 31, 180, 255));

    PopPatternStyle solid;
    solid.mode = QStringLiteral("comic_sunburst");
    solid.colorA = QColor("#FFE600");
    solid.colorB = QColor("#FF2E93");
    solid.colorC = QColor("#2B6BFF");
    solid.ink = QColor("#0A0A0C");
    solid.background = QColor("#000000");
    solid.density = 14.0;
    const QImage solidImg = render(solid, 0.8);

    PopPatternStyle textured = solid;
    textured.useTextureA = true;
    textured.textureA = tex;
    const QImage texturedImg = render(textured, 0.8);
    CHECK(texturedImg != solidImg);
    int distinct = 0, lit = 0;
    stats(texturedImg, &distinct, &lit);
    CHECK(distinct > 20);
    CHECK(lit > 500);

    // A texture switch without a connected image safely falls back to the solid colour.
    PopPatternStyle unwired = solid;
    unwired.useTextureA = true;
    const QImage fallbackImg = render(unwired, 0.8);
    CHECK(fallbackImg == solidImg);

    // All three slots can be texture driven at once.
    PopPatternStyle allTex = solid;
    allTex.useTextureA = allTex.useTextureB = allTex.useTextureC = true;
    allTex.textureA = tex;
    QImage texB = tex;
    for (int y = 0; y < texB.height(); ++y)
        for (int x = 0; x < texB.width(); ++x)
            texB.setPixel(x, y, qRgba(180, (x * 255) / 31, (y * 255) / 31, 255));
    allTex.textureB = texB;
    allTex.textureC = texB.mirrored(true, false);
    const QImage allTexImg = render(allTex, 0.8);
    CHECK(allTexImg != solidImg);
    stats(allTexImg, &distinct, &lit);
    CHECK(distinct > 20);

    if (const char* dir = std::getenv("RONA_POP_PREVIEW_DIR")) {
        const QString base = QString::fromLocal8Bit(dir) + "/";
        CHECK(texturedImg.save(base + "pop_textured_slot.png"));
        CHECK(allTexImg.save(base + "pop_all_texture_slots.png"));
        // Hazard mode should show the textured primary ground between ink stripes.
        PopPatternStyle hazardTex = solid;
        hazardTex.mode = QStringLiteral("hazard_stripes");
        hazardTex.useTextureA = true;
        hazardTex.textureA = tex;
        CHECK(render(hazardTex, 0.8).save(base + "pop_hazard_textured.png"));
    }
}

TEST_CASE("Batch 2 source renderers paint every layout mode") {
    // diagram_hud draws text, which needs a real QGuiApplication platform integration.
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char arg0[] = "rona-tests";
        static char* argv[] = {arg0, nullptr};
        static QGuiApplication guiApp(argc, argv);
        (void)guiApp;
    }

    auto countPixels = [](const QImage& img, int minSum) {
        int count = 0;
        for (int y = 0; y < img.height(); y += 2) {
            const QRgb* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); x += 2) {
                const QRgb px = scan[x];
                if (qAlpha(px) > 16 && qRed(px) + qGreen(px) + qBlue(px) > minSum) ++count;
            }
        }
        return count;
    };
    auto savePreview = [](const QImage& img, const QString& name) {
        if (const char* dir = std::getenv("RONA_BATCH2_PREVIEW_DIR")) {
            QDir outDir(QString::fromLocal8Bit(dir));
            outDir.mkpath(QStringLiteral("."));
            CHECK(img.save(outDir.filePath(name)));
        }
    };

    SECTION("sticker cutout") {
        using rona::visual::StickerCutoutStyle;
        using rona::visual::paintStickerCutout;
        const char* modes[] = {"grid", "random", "aligned"};
        for (const char* mode : modes) {
            QImage img(480, 270, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            StickerCutoutStyle style;
            style.mode = QString::fromLatin1(mode);
            style.colorA = QColor("#FFE600");
            style.colorB = QColor("#B18CFF");
            style.background = QColor("#0A0A0C");
            style.ink = QColor("#0A0A0C");
            style.spacing = 34.0;
            style.size = 46.0;
            style.seed = 11.0;
            QPainter painter(&img);
            painter.fillRect(img.rect(), style.background); // runtime fills backdrop first
            paintStickerCutout(painter, img.width(), img.height(), 1.0, style);
            painter.end();
            INFO("sticker mode " << mode);
            CHECK(countPixels(img, 40) > 300);
            savePreview(img, QStringLiteral("sticker_%1.png").arg(QString::fromLatin1(mode)));
        }
    }

    SECTION("collage patchwork") {
        using rona::visual::CollagePatchworkStyle;
        using rona::visual::paintCollagePatchwork;
        const char* modes[] = {"grid", "random", "brick", "organic"};
        for (const char* mode : modes) {
            QImage img(480, 270, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            CollagePatchworkStyle style;
            style.mode = QString::fromLatin1(mode);
            style.colorA = QColor("#80FFD2");
            style.colorB = QColor("#B18CFF");
            style.background = QColor("#0A0A0C");
            style.ink = QColor("#0A0A0C");
            style.gridSize = 48.0;
            style.variation = 15.0;
            style.spacing = 6.0;
            style.seed = 7.0;
            QPainter painter(&img);
            painter.fillRect(img.rect(), style.background);
            paintCollagePatchwork(painter, img.width(), img.height(), 1.0, style);
            painter.end();
            INFO("collage mode " << mode);
            CHECK(countPixels(img, 40) > 300);
            savePreview(img, QStringLiteral("collage_%1.png").arg(QString::fromLatin1(mode)));
        }
    }

    SECTION("diagram hud") {
        using rona::visual::DiagramHUDStyle;
        using rona::visual::paintDiagramHUD;
        {
            QImage img(640, 360, QImage::Format_ARGB32_Premultiplied);
            DiagramHUDStyle style;
            style.mode = QStringLiteral("resolution");
            style.colorA = QColor("#80FFD2");
            style.colorB = QColor("#B18CFF");
            style.background = QColor("#0A0A0C");
            style.ink = QColor("#E8E8EA");
            style.fontSize = 20.0;
            style.padding = 14.0;
            QPainter painter(&img);
            paintDiagramHUD(painter, img.width(), img.height(), 0.0, style);
            painter.end();
            CHECK(img.pixelColor(2, 2).alpha() == 255);
            CHECK(countPixels(img, 40) > 100); // border + text
            savePreview(img, QStringLiteral("diagram_resolution.png"));
        }
        {
            QImage img(640, 360, QImage::Format_ARGB32_Premultiplied);
            DiagramHUDStyle style;
            style.mode = QStringLiteral("colour_swatch");
            style.colorA = QColor("#80FFD2");
            style.colorB = QColor("#B18CFF");
            style.background = QColor("#0A0A0C");
            style.ink = QColor("#0A0A0C");
            style.fontSize = 18.0;
            style.padding = 14.0;
            QPainter painter(&img);
            paintDiagramHUD(painter, img.width(), img.height(), 0.0, style);
            painter.end();
            CHECK(countPixels(img, 320) > 500); // bright swatch fills
            savePreview(img, QStringLiteral("diagram_swatch.png"));
        }
    }
}

TEST_CASE("Batch 2 catalog exposes the Sticker Patchwork and Cosmic Astrolabe presets") {
    const SourceFamily* sticker = findSourceFamily("sticker_cutout");
    REQUIRE(sticker != nullptr);
    bool hasStickerPatchwork = false;
    for (const SourceFamilyPreset& p : sticker->presets) {
        if (p.id == "sticker-patchwork") {
            hasStickerPatchwork = true;
            CHECK(p.name == "Sticker Patchwork");
            CHECK(p.params.value("variation", 0.0f) == 20.0f);
        }
    }
    CHECK(hasStickerPatchwork);

    const SourceFamily* hud = findSourceFamily("diagram_hud");
    REQUIRE(hud != nullptr);
    bool hasCosmicAstrolabe = false;
    for (const SourceFamilyPreset& p : hud->presets) {
        if (p.id == "cosmic-astrolabe") {
            hasCosmicAstrolabe = true;
            CHECK(p.name == "Cosmic Astrolabe");
            CHECK(p.params.value("width", 0.0f) == 400.0f);
        }
    }
    CHECK(hasCosmicAstrolabe);

    // The presets must also survive building the generator graph for the source picker.
    const json stickerSettings = familySettings(*sticker, "sticker-patchwork", 64.0, 640, 360);
    CHECK(stickerSettings.value("graph", json::object()).contains("nodes"));

    const SourceFamily* collage = findSourceFamily("collage_patchwork");
    REQUIRE(collage != nullptr);
    CHECK_FALSE(collage->presets.empty());
}

TEST_CASE("source family settings build a wired generator graph") {
    const SourceFamily* lines = findSourceFamily("lines");
    REQUIRE(lines != nullptr);
    const json settings = familySettings(*lines, "neon-up", 128.0, 1280, 720);
    REQUIRE(settings.value("width", 0) == 1280);
    REQUIRE(settings.value("height", 0) == 720);

    const NodeGraph graph = NodeGraph::fromJson(settings["graph"]);
    REQUIRE(graph.nodes.size() == 2);
    REQUIRE(graph.nodes[0].type == "pattern");
    REQUIRE(graph.nodes[0].params.value("mode", std::string()) == "lines");
    REQUIRE(graph.nodes[0].params.value("color", std::string()) == "#FF4FA3");
    const NodeTypeSpec* patternSpec = findNodeType("pattern");
    REQUIRE(patternSpec != nullptr);
    REQUIRE(graph.exposed.size() == patternSpec->params.size());
    for (const NodeParamSpec& param : patternSpec->params)
        REQUIRE(graph.isExposed(1, param.key));
    REQUIRE(graph.cables.size() == 1);
    REQUIRE(graph.cables[0].from == graph.nodes[0].id);
    REQUIRE(graph.cables[0].to == graph.nodes[1].id);
    REQUIRE(familyClipName(*lines, "neon-up") == "Neon Up");
    REQUIRE(familyClipName(*lines, "") == "Lines");
}

TEST_CASE("particle_life is a standalone visible visual source with presets") {
    const NodeTypeSpec* spec = findNodeType("particle_life");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Visual);
    REQUIRE(spec->category == NodeCategory::VisualSource);
    REQUIRE_FALSE(spec->hidden);
    bool inPalette = false;
    for (const NodeTypeSpec& visible : nodeTypeSpecs())
        if (visible.type == "particle_life") inPalette = true;
    REQUIRE(inPalette);

    const SourceFamily* family = findSourceFamily("particle_life");
    REQUIRE(family != nullptr);
    REQUIRE(family->generator == "particle_life");
    REQUIRE(family->presets.size() >= 4);

    for (const SourceFamilyPreset& preset : family->presets) {
        const json settings = familySettings(*family, preset.id, 64.0, 1280, 720);
        const NodeGraph graph = NodeGraph::fromJson(settings["graph"]);
        REQUIRE(graph.nodes.size() == 2);
        REQUIRE(graph.nodes[0].type == "particle_life");
        REQUIRE(graph.nodes[1].type == "output");
        REQUIRE(graph.exposed.size() == spec->params.size());
        for (const NodeParamSpec& param : spec->params)
            REQUIRE(graph.isExposed(1, param.key));
        CompiledGraph compiled;
        std::string error;
        REQUIRE(compileNodeGraph(graph, compiled, &error));
        REQUIRE(error.empty());
    }
}

TEST_CASE("heavy particle and ribbon visual nodes are hidden from the palette only") {
    // The Particle 3D source family was removed from the catalog together with its nodes.
    REQUIRE(findSourceFamily("particle_sparks") == nullptr);

    const char* hiddenTypes[] = {"points_generator", "particle_simulate", "orbit_camera",
                                 "particle_render", "particle_morph", "audio_ribbon"};
    for (const char* type : hiddenTypes) {
        INFO("hidden node " << type);
        // Legacy saved graphs still resolve the spec and compile.
        const NodeTypeSpec* spec = findNodeType(type);
        REQUIRE(spec != nullptr);
        bool inPalette = false;
        for (const NodeTypeSpec& visible : nodeTypeSpecs()) {
            if (visible.type == type) inPalette = true;
        }
        REQUIRE_FALSE(inPalette);
    }

    // A legacy particle graph still compiles even though the nodes are hidden.
    NodeGraph legacy;
    auto makeNode = [](uint32_t id, const std::string& type) {
        NodeGraphNode node;
        node.id = id;
        node.type = type;
        if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
        return node;
    };
    legacy.nodes = {makeNode(1, "points_generator"), makeNode(2, "particle_simulate"),
                    makeNode(3, "orbit_camera"), makeNode(4, "particle_render"),
                    makeNode(5, "output")};
    legacy.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 3, "in"},
                     NodeGraphCable{3, "out", 4, "in"}, NodeGraphCable{4, "out", 5, "in"}};
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(legacy, compiled, &error));
    REQUIRE(error.empty());
}

TEST_CASE("bassline generator is genre-aware and renders every kick-bass style") {
    const NodeTypeSpec* spec = findNodeType("bassline_generator");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Audio);
    REQUIRE(spec->label == "Bassline Generator");
    auto hasOutput = [&](const char* name, NodePortType type) {
        for (const NodePortSpec& port : spec->outputs)
            if (port.name == name && port.type == type) return true;
        return false;
    };
    REQUIRE(hasOutput("audio", NodePortType::Audio));
    REQUIRE(hasOutput("midi", NodePortType::Midi));
    REQUIRE(hasOutput("mod", NodePortType::Float));

    auto makeNode = [](uint32_t id, const std::string& type, const json& params) {
        NodeGraphNode node;
        node.id = id;
        node.type = type;
        if (const NodeTypeSpec* s = findNodeType(type)) node.params = defaultParams(*s);
        for (auto it = params.begin(); it != params.end(); ++it) node.params[it.key()] = it.value();
        return node;
    };
    const json defaults = defaultParams(*spec);
    NodeGraph direct;
    direct.nodes = {makeNode(1, "bassline_generator", json::object()),
                    makeNode(2, "audio_output", json::object())};
    direct.cables = {NodeGraphCable{1, "audio", 2, "in"}};
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(direct, compiled, &error));
    REQUIRE_FALSE(nodeGraphIsStatic(direct));

    // MIDI output drives an external synth too.
    NodeGraph midiChain;
    midiChain.nodes = {makeNode(1, "bassline_generator", json::object()),
                       makeNode(2, "synth", json::object()),
                       makeNode(3, "audio_output", json::object())};
    midiChain.cables = {NodeGraphCable{1, "midi", 2, "in"},
                        NodeGraphCable{2, "out", 3, "in"}};
    CompiledGraph midiCompiled;
    REQUIRE(compileNodeGraph(midiChain, midiCompiled, &error));

    struct GenreCase {
        const char* id;
        float minPeak;
    };
    const GenreCase genres[] = {
        {"tech_house", 0.01f}, {"techno", 0.01f},  {"melodic_techno", 0.01f},
        {"dubstep", 0.01f},    {"drum_and_bass", 0.01f}, {"trance", 0.01f},
        {"afro_house", 0.01f}, {"hard_dance", 0.01f},
    };
    for (const GenreCase& gc : genres) {
        json params = defaults;
        params["genre"] = gc.id;
        params["seed"] = 7.0f;
        params["density"] = 0.6f;
        params["variation"] = 0.25f;
        const BasslineConfig cfg = basslineConfigFromJson(params);
        REQUIRE(std::string(basslineGenreId(cfg.genre)) == gc.id);
        BasslineGeneratorEngine engine;
        engine.configure(cfg);
        REQUIRE(engine.loopBeats() == Catch::Approx(4.0));
        REQUIRE(!engine.notes().empty());
        REQUIRE(engine.basePitchHz() > 20.0f);
        REQUIRE(engine.kickFundamentalHz() > 20.0f);
        const auto& notes = engine.notes();
        for (size_t i = 0; i < notes.size(); ++i) {
            REQUIRE(notes[i].start >= 0.0);
            REQUIRE(notes[i].start < engine.loopBeats());
            REQUIRE(notes[i].length > 0.0);
            REQUIRE(notes[i].pitch >= 12);
            REQUIRE(notes[i].pitch <= 84);
            REQUIRE(notes[i].velocity > 0.0f);
            if (i > 0) {
                REQUIRE(notes[i - 1].start <= notes[i].start);
                REQUIRE(notes[i - 1].start + notes[i - 1].length <= notes[i].start + 1e-6);
            }
        }

        std::vector<ScheduledMidiEvent> events;
        float modOut = 0.0f;
        engine.evaluateTickRange(0, 4 * 960, 960, events, modOut);
        REQUIRE(events.size() >= 2);
        int onCount = 0, offCount = 0;
        for (size_t i = 0; i < events.size(); ++i) {
            REQUIRE(events[i].execute_tick < 4 * 960);
            if (i > 0) REQUIRE(events[i - 1].execute_tick <= events[i].execute_tick);
            if (events[i].type == ScheduledMidiEvent::Type::NoteOn) ++onCount;
            if (events[i].type == ScheduledMidiEvent::Type::NoteOff) ++offCount;
        }
        REQUIRE(onCount >= 1);
        REQUIRE(offCount >= 1);
        REQUIRE(modOut > 0.0f);

        // Simulate two seconds of blocks at 48 kHz / 120 BPM through the built-in voice.
        BasslineGeneratorEngine audio;
        audio.configure(cfg);
        constexpr double sr = 48000.0;
        constexpr double bpm = 120.0;
        constexpr int blockFrames = 512;
        double time = 0.0;
        double beat = 0.0;
        float peak = 0.0f;
        bool allFinite = true;
        for (int block = 0; block < 190; ++block) {
            const double startBeat = time * bpm / 60.0;
            const double endTime = time + static_cast<double>(blockFrames) / sr;
            const double endBeat = endTime * bpm / 60.0;
            const uint64_t startTick =
                static_cast<uint64_t>(std::llround(startBeat * 960.0));
            const uint64_t endTick = static_cast<uint64_t>(std::llround(endBeat * 960.0));
            std::vector<ScheduledMidiEvent> blockEvents;
            float blockMod = 0.0f;
            audio.evaluateTickRange(startTick, endTick, 960, blockEvents, blockMod);
            struct OffsetEvent {
                int offset = 0;
                ScheduledMidiEvent ev;
            };
            std::vector<OffsetEvent> scheduled;
            for (const ScheduledMidiEvent& ev : blockEvents) {
                const double evBeat = static_cast<double>(ev.execute_tick) / 960.0;
                const int off = std::clamp(
                    static_cast<int>(std::lround((evBeat - startBeat) * 60.0 / bpm * sr)),
                    0, blockFrames - 1);
                scheduled.push_back({off, ev});
            }
            std::stable_sort(scheduled.begin(), scheduled.end(),
                             [](const OffsetEvent& a, const OffsetEvent& b) {
                                 return a.offset < b.offset;
                             });
            size_t cursor = 0;
            for (int i = 0; i < blockFrames; ++i) {
                while (cursor < scheduled.size() && scheduled[cursor].offset <= i) {
                    audio.triggerEvent(scheduled[cursor].ev);
                    ++cursor;
                }
                const float sample = audio.renderSample(
                    static_cast<float>(sr), static_cast<float>(beat));
                if (!std::isfinite(sample)) allFinite = false;
                peak = std::max(peak, std::fabs(sample));
                beat += bpm / 60.0 / sr;
            }
            time = endTime;
        }
        REQUIRE(allFinite);
        REQUIRE(peak > gc.minPeak);
        REQUIRE(audio.lastEnvelope() >= 0.0f);
        REQUIRE(audio.lastEnvelope() <= 1.0f);
    }

    // Sidechain follows the genre kick grid and can be disabled.
    json techParams = defaults;
    techParams["genre"] = "tech_house";
    techParams["sidechain"] = 1.0f;
    BasslineGeneratorEngine duck;
    duck.configure(basslineConfigFromJson(techParams));
    REQUIRE(duck.duckGainAtBeat(0.0) < 0.45f);
    REQUIRE(duck.duckGainAtBeat(1.5) > 0.85f);
    techParams["sidechain"] = 0.0f;
    duck.configure(basslineConfigFromJson(techParams));
    REQUIRE(duck.duckGainAtBeat(0.0) == Catch::Approx(1.0));
    REQUIRE(duck.duckGainAtBeat(1.5) == Catch::Approx(1.0));
}

TEST_CASE("MIDI clip bassline style library enriches the random part generator") {
    const auto& styles = midiBassStyles();
    REQUIRE(styles.size() == 8);
    std::set<std::string> styleIds;
    for (const MidiGenreInfo& style : styles) {
        REQUIRE(style.id[0] != '\0');
        REQUIRE(style.name[0] != '\0');
        REQUIRE(styleIds.insert(style.id).second);
    }

    auto signature = [](const std::vector<MidiClipNote>& notes) {
        std::vector<std::string> out;
        for (const MidiClipNote& n : notes) {
            char buf[96]{};
            std::snprintf(buf, sizeof(buf), "%.4f/%.4f/%d/%.3f", n.start, n.length, n.pitch,
                          n.velocity);
            out.emplace_back(buf);
        }
        return out;
    };

    for (const MidiGenreInfo& style : styles) {
        MidiPartGenOptions opts;
        opts.part = MidiPartKind::Bassline;
        opts.bass_style = style.id;
        opts.root = 9;
        opts.scale_index = 1; // Natural Minor
        opts.density = 0.6;
        opts.variation = 0.3;
        const std::vector<MidiClipNote> notes = generateMidiPart(8.0, 4, opts, 12345u);
        REQUIRE(!notes.empty());
        bool secondBar = false;
        for (size_t i = 0; i < notes.size(); ++i) {
            const MidiClipNote& n = notes[i];
            REQUIRE(n.start >= 0.0);
            REQUIRE(n.start < 8.0);
            REQUIRE(n.length > 0.0);
            REQUIRE(n.pitch >= 0);
            REQUIRE(n.pitch <= 127);
            REQUIRE(n.velocity > 0.0f);
            REQUIRE(n.velocity <= 1.0f);
            REQUIRE(isPitchInMidiClipScale(n.pitch, opts.root, opts.scale_index));
            if (n.start >= 4.0) secondBar = true;
            if (i > 0) {
                REQUIRE(notes[i - 1].start <= n.start);
                REQUIRE(notes[i - 1].start + notes[i - 1].length <= n.start + 1e-6);
            }
        }
        REQUIRE(secondBar);
    }

    // Seeds vary the phrase; Reroll in the MIDI editor produces new basslines per style.
    MidiPartGenOptions seedOpts;
    seedOpts.part = MidiPartKind::Bassline;
    seedOpts.bass_style = "tech_house";
    seedOpts.root = 0;
    seedOpts.density = 0.6;
    seedOpts.variation = 0.3;
    const auto seedA = signature(generateMidiPart(4.0, 4, seedOpts, 11u));
    const auto seedB = signature(generateMidiPart(4.0, 4, seedOpts, 97u));
    REQUIRE(seedA != seedB);

    // Octave option transposes the whole bassline by 12 semitones.
    MidiPartGenOptions octBase = seedOpts;
    octBase.bass_style = "trance";
    const auto notes0 = generateMidiPart(4.0, 4, octBase, 7u);
    MidiPartGenOptions octUp = octBase;
    octUp.octave = 1;
    const auto notesUp = generateMidiPart(4.0, 4, octUp, 7u);
    REQUIRE(notes0.size() == notesUp.size());
    for (size_t i = 0; i < notes0.size(); ++i) {
        REQUIRE(notesUp[i].pitch == std::clamp(notes0[i].pitch + 12, 0, 127));
    }

    // Every MIDI Clip scale (including Arabic/Persian/Indian and Javanese laras) stays in key.
    REQUIRE(midiClipScaleCount() == 25);
    for (int scaleIndex = 0; scaleIndex < midiClipScaleCount(); ++scaleIndex) {
        MidiPartGenOptions scaleOpts = seedOpts;
        scaleOpts.scale_index = scaleIndex;
        scaleOpts.root = 2;
        const auto notes = generateMidiPart(4.0, 4, scaleOpts, 5u);
        REQUIRE(!notes.empty());
        for (const MidiClipNote& n : notes) {
            INFO("scale " << scaleIndex << " pitch " << n.pitch);
            REQUIRE(isPitchInMidiClipScale(n.pitch, 2, scaleIndex));
        }
    }

    // Long clips repeat the 4-bar pattern; legacy empty style still uses Genre A/B.
    MidiPartGenOptions longOpts = seedOpts;
    longOpts.bass_style = "drum_and_bass";
    const auto longNotes = generateMidiPart(20.0, 4, longOpts, 21u);
    bool afterSixteen = false;
    for (const MidiClipNote& n : longNotes)
        if (n.start >= 16.0) afterSixteen = true;
    REQUIRE(afterSixteen);
    MidiPartGenOptions legacy = seedOpts;
    legacy.bass_style.clear();
    legacy.genre_a = "techno";
    REQUIRE(!generateMidiPart(4.0, 4, legacy, 5u).empty());
}

TEST_CASE("bassline generator templates cover all eight tutorial genres") {
    const SourceFamily* bass = findSourceFamily("bassline_generator");
    REQUIRE(bass != nullptr);
    REQUIRE(bass->name == "Bassline Generator");
    REQUIRE(bass->presets.size() == 8);
    auto typeOf = [](const NodeGraph& graph, uint32_t id) -> std::string {
        const NodeGraphNode* node = graph.findNode(id);
        return node ? node->type : std::string();
    };
    auto hasCable = [](const NodeGraph& graph, uint32_t from, const char* fromPort,
                       uint32_t to, const char* toPort) {
        for (const NodeGraphCable& cable : graph.cables) {
            if (cable.from == from && cable.from_port == fromPort && cable.to == to &&
                cable.to_port == toPort)
                return true;
        }
        return false;
    };
    for (const char* presetId : {"tech_house", "techno", "melodic_techno", "dubstep",
                                 "drum_and_bass", "trance", "afro_house", "hard_dance"}) {
        const json settings = familySettings(*bass, presetId, 120.0, 1280, 720);
        REQUIRE(settings.contains("graph"));
        const NodeGraph graph = NodeGraph::fromJson(settings["graph"]);
        REQUIRE(typeOf(graph, 1) == "bassline_generator");
        REQUIRE(typeOf(graph, 2) == "audio_output");
        REQUIRE(typeOf(graph, 3) == "pattern");
        REQUIRE(typeOf(graph, 4) == "output");
        REQUIRE(graph.findNode(1) != nullptr);
        REQUIRE(graph.findNode(1)->params.value("genre", std::string()) == presetId);
        REQUIRE(hasCable(graph, 1, "audio", 2, "in"));
        REQUIRE(hasCable(graph, 1, "mod", 3, "thickness"));
        REQUIRE(hasCable(graph, 1, "mod", 3, "angle"));
        REQUIRE(hasCable(graph, 3, "out", 4, "in"));
        CompiledGraph compiled;
        std::string error;
        REQUIRE(compileNodeGraph(graph, compiled, &error));
        REQUIRE(error.empty());
        REQUIRE_FALSE(nodeGraphIsStatic(graph));
    }
}

TEST_CASE("user presets round-trip node graphs and inline pages") {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "rona-source-catalog-test";
    std::error_code code;
    std::filesystem::remove_all(dir, code);

    Clip nodesClip;
    nodesClip.name = "Neon Lines";
    nodesClip.source = json{{"id", "rona_nodes"},
                            {"type", "obs"},
                            {"settings", familySettings(*findSourceFamily("lines"), "neon-up",
                                                        120.0, 1280, 720)}};
    nodesClip.source["settings"]["output_format"] = "16:9";
    UserSourcePreset captured;
    std::string error;
    REQUIRE(captureUserPreset(nodesClip, captured, &error));
    REQUIRE(captured.engine == "nodes");
    REQUIRE(captured.key.size() == 16);
    REQUIRE(captured.source["settings"].contains("graph"));
    REQUIRE(captured.source["settings"]["output_format"] == "16:9");

    captured.name = "My Neon Lines";
    REQUIRE(saveUserPreset(dir.string(), captured, &error));
    REQUIRE(std::filesystem::exists(dir));
    const auto loaded = loadUserPresets(dir.string());
    REQUIRE(loaded.size() == 1);
    REQUIRE(loaded[0].name == "My Neon Lines");
    REQUIRE(loaded[0].key == captured.key);

    json source;
    REQUIRE(instantiateUserPreset(loaded[0], source, &error));
    REQUIRE(source["id"] == "rona_nodes");
    REQUIRE(source["settings"]["graph"] == captured.source["settings"]["graph"]);

    // Saving the same key under a new name replaces the old file.
    UserSourcePreset renamed = captured;
    renamed.name = "Renamed";
    REQUIRE(saveUserPreset(dir.string(), renamed, &error));
    REQUIRE(loadUserPresets(dir.string()).size() == 1);
    REQUIRE(loadUserPresets(dir.string())[0].name == "Renamed");

    Clip page;
    page.name = "Clock";
    page.source = json{{"id", "browser_source"},
                       {"type", "obs"},
                       {"settings", json{{"mode", "code"},
                                         {"code", json{{"html", "<b>x</b>"},
                                                       {"css", ""},
                                                       {"js", "console.log(1)"}}},
                                         {"url", "http://127.0.0.1/code/abc?v=3"},
                                         {"code_token", "abc"},
                                         {"code_version", 3},
                                         {"local_file", false}}}};
    UserSourcePreset pagePreset;
    REQUIRE(captureUserPreset(page, pagePreset, &error));
    REQUIRE(pagePreset.engine == "website");
    REQUIRE(pagePreset.source["settings"]["url"] == "");
    REQUIRE(pagePreset.source["settings"]["code_token"] == "");
    REQUIRE(pagePreset.source["settings"]["code_version"] == 1);

    json pageSource;
    REQUIRE(instantiateUserPreset(pagePreset, pageSource, &error));
    REQUIRE(pageSource["settings"]["mode"] == "code");
    REQUIRE(pageSource["settings"]["url"] == "");

    REQUIRE(deleteUserPreset(dir.string(), pagePreset.key) == false);
    REQUIRE(deleteUserPreset(dir.string(), captured.key));
    REQUIRE(loadUserPresets(dir.string()).empty());
    std::filesystem::remove_all(dir, code);
}

TEST_CASE("unsupported sources cannot be saved as presets") {
    Clip color;
    color.name = "Color";
    color.source = json{{"id", "color_source"}, {"type", "obs"}, {"settings", json::object()}};
    UserSourcePreset preset;
    std::string error;
    REQUIRE_FALSE(captureUserPreset(color, preset, &error));
    REQUIRE(!error.empty());
}

TEST_CASE("code document builder wraps fragments and injects into full pages") {
    const std::string fragment =
        buildCodeDocument("<h1>Hi</h1>", "h1{color:red}", "console.log(1)");
    REQUIRE(fragment.rfind("<!doctype html>", 0) == 0);
    REQUIRE(fragment.find("<style>") != std::string::npos);
    REQUIRE(fragment.find("h1{color:red}") != std::string::npos);
    REQUIRE(fragment.find("<script>") != std::string::npos);
    REQUIRE(fragment.find("console.log(1)") != std::string::npos);
    REQUIRE(fragment.find("<h1>Hi</h1>") < fragment.find("<script>"));

    // Served pages load the JS from its own file, so browser errors carry the same line
    // numbers as the JS editor; the document only holds the reference.
    const std::string linked = buildCodeDocument(
        "<h1>Hi</h1>", "h1{color:red}", "console.log(1)", "/code/abc/script.js?v=4");
    REQUIRE(linked.find("<script src=\"/code/abc/script.js?v=4\"></script>") !=
            std::string::npos);
    REQUIRE(linked.find("console.log(1)") == std::string::npos);

    const std::string full = buildCodeDocument(
        "<!doctype html><html><head><title>x</title></head><body><p>y</p></body></html>",
        "body{margin:0}", "let a=1;");
    REQUIRE(full.find("<style>") < full.find("</head>"));
    REQUIRE(full.find("let a=1;") < full.find("</body>"));

    // A page that prints "</script>" inside a string must not end its own script block.
    const std::string guarded = buildCodeDocument("", "", "var s='</script>';");
    REQUIRE(guarded.find("</script>';") == std::string::npos);
    REQUIRE(guarded.find("<\\/script>") != std::string::npos);
}

TEST_CASE("hyper cube node exposes the tesseract controls") {
    const NodeTypeSpec* spec = findNodeType("hypercube");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Visual);
    REQUIRE(spec->outputs.size() == 1);

    const json defaults = defaultParams(*spec);
    REQUIRE(defaults["rot3d_x"].get<float>() == Catch::Approx(190.0f));
    REQUIRE(defaults["rot3d_y"].get<float>() == Catch::Approx(-70.0f));
    REQUIRE(defaults["rot3d_z"].get<float>() == Catch::Approx(160.0f));
    REQUIRE(defaults["hyper_x"].get<float>() == Catch::Approx(180.0f));
    REQUIRE(defaults["hyper_y"].get<float>() == Catch::Approx(490.0f));
    REQUIRE(defaults["hyper_z"].get<float>() == Catch::Approx(120.0f));
    REQUIRE(defaults["distance"].get<float>() == Catch::Approx(4.2f));
    REQUIRE(defaults["speed"].get<float>() == Catch::Approx(1.0f));
    REQUIRE(defaults["edges"].get<bool>());
    REQUIRE(defaults["faces"].get<bool>());
    REQUIRE_FALSE(defaults["dots"].get<bool>());
    REQUIRE(defaults["color"].get<std::string>() == "#5DFF00");

    NodeGraph graph;
    NodeGraphNode cube;
    cube.id = 1;
    cube.type = "hypercube";
    cube.params = defaults;
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    graph.nodes = {cube, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}};
    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(graph, compiled));
}

TEST_CASE("static graphs are detected for frame caching") {
    auto graphWith = [](const std::string& type, const json& params) {
        NodeGraph graph;
        NodeGraphNode node;
        node.id = 1;
        node.type = type;
        node.params = params;
        NodeGraphNode output;
        output.id = 2;
        output.type = "output";
        graph.nodes = {node, output};
        graph.cables = {NodeGraphCable{1, "out", 2, "in"}};
        return graph;
    };

    const json solid = defaultParams(*findNodeType("solid"));
    REQUIRE(nodeGraphIsStatic(graphWith("solid", solid)));
    REQUIRE(nodeGraphIsStatic(graphWith("gradient", defaultParams(*findNodeType("gradient")))));
    json colorField = defaultParams(*findNodeType("color_field"));
    REQUIRE(nodeGraphIsStatic(graphWith("color_field", colorField)));
    colorField["mode"] = "gradient";
    REQUIRE(nodeGraphIsStatic(graphWith("color_field", colorField)));
    colorField["mode"] = "checker";
    REQUIRE(nodeGraphIsStatic(graphWith("color_field", colorField)));
    colorField["speed"] = 0.5f;
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("color_field", colorField)));
    REQUIRE(nodeGraphIsStatic(graphWith("testcard", defaultParams(*findNodeType("testcard")))));

    // Generators default to motion; zero speed makes them cacheable.
    json checker = defaultParams(*findNodeType("checker"));
    checker["speed"] = 0.0f;
    REQUIRE(nodeGraphIsStatic(graphWith("checker", checker)));
    checker["speed"] = 0.25f;
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("checker", checker)));

    json text = defaultParams(*findNodeType("text"));
    REQUIRE(text["motion"].get<std::string>() == "none");
    REQUIRE(nodeGraphIsStatic(graphWith("text", text)));
    text["motion"] = "wave";
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("text", text)));

    // Hyper cube idles only when it neither spins nor follows the beat.
    json cube = defaultParams(*findNodeType("hypercube"));
    cube["speed"] = 0.0f;
    cube["bpm_sync"] = false;
    REQUIRE(nodeGraphIsStatic(graphWith("hypercube", cube)));
    cube["speed"] = 1.0f;
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("hypercube", cube)));
    cube["speed"] = 0.0f;
    cube["bpm_sync"] = true;
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("hypercube", cube)));

    // Animated generators and anything unknown stay on the per-frame path.
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("pattern", defaultParams(*findNodeType("pattern")))));
    REQUIRE_FALSE(nodeGraphIsStatic(graphWith("strobe", defaultParams(*findNodeType("strobe")))));
}

TEST_CASE("particle pipeline and control nodes compile as typed graphs") {
    const NodeTypeSpec* pointsSpec = findNodeType("points_generator");
    const NodeTypeSpec* simSpec = findNodeType("particle_simulate");
    const NodeTypeSpec* camSpec = findNodeType("orbit_camera");
    const NodeTypeSpec* renderSpec = findNodeType("particle_render");
    const NodeTypeSpec* timerSpec = findNodeType("timer");
    const NodeTypeSpec* mathSpec = findNodeType("math_op");
    REQUIRE(pointsSpec != nullptr);
    REQUIRE(simSpec != nullptr);
    REQUIRE(camSpec != nullptr);
    REQUIRE(renderSpec != nullptr);
    REQUIRE(timerSpec != nullptr);
    REQUIRE(mathSpec != nullptr);
    REQUIRE(timerSpec->outputs.size() == 1);
    REQUIRE(timerSpec->outputs[0].type == NodePortType::Float);
    REQUIRE(mathSpec->outputs.size() == 1);
    REQUIRE(mathSpec->outputs[0].type == NodePortType::Float);

    auto makeNode = [](uint32_t id, const std::string& type, float x, float y) {
        NodeGraphNode node;
        node.id = id;
        node.type = type;
        node.x = x;
        node.y = y;
        if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
        return node;
    };

    NodeGraph graph;
    graph.nodes = {makeNode(1, "points_generator", 0, 0),
                   makeNode(2, "particle_simulate", 220, 0),
                   makeNode(3, "orbit_camera", 440, 0),
                   makeNode(4, "particle_render", 660, 0),
                   makeNode(5, "output", 900, 0)};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 3, "in"},
                    NodeGraphCable{3, "out", 4, "in"}, NodeGraphCable{4, "out", 5, "in"}};
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    REQUIRE(error.empty());
    REQUIRE(compiled.order.size() == 5);
    REQUIRE_FALSE(nodeGraphIsStatic(graph));

    // Orbit Camera also works as a side camera wired to Particle Render's `camera` port.
    NodeGraph sideCam;
    sideCam.nodes = {makeNode(1, "points_generator", 0, 0),
                     makeNode(2, "particle_simulate", 220, 0),
                     makeNode(3, "orbit_camera", 220, 180),
                     makeNode(4, "particle_render", 520, 0),
                     makeNode(5, "output", 760, 0)};
    sideCam.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 4, "in"},
                      NodeGraphCable{3, "out", 4, "camera"}, NodeGraphCable{4, "out", 5, "in"}};
    CompiledGraph sideCompiled;
    REQUIRE(compileNodeGraph(sideCam, sideCompiled, &error));

    // Timer -> Math/Vector -> particle parameter modulation stays Float-typed.
    NodeGraph control;
    control.nodes = {makeNode(1, "timer", 0, 0), makeNode(2, "math_op", 200, 0),
                     makeNode(3, "points_generator", 400, 0),
                     makeNode(4, "particle_render", 620, 0),
                     makeNode(5, "output", 860, 0)};
    control.cables = {NodeGraphCable{1, "out", 2, "a"}, NodeGraphCable{2, "out", 3, "radius"},
                      NodeGraphCable{3, "out", 4, "in"}, NodeGraphCable{4, "out", 5, "in"}};
    CompiledGraph controlCompiled;
    REQUIRE(compileNodeGraph(control, controlCompiled, &error));
    REQUIRE_FALSE(nodeGraphIsStatic(control));

    // Texture ports still reject mismatched Float wiring.
    NodeGraph wrongType;
    wrongType.nodes = {makeNode(1, "timer", 0, 0), makeNode(2, "particle_render", 200, 0),
                       makeNode(3, "output", 440, 0)};
    wrongType.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 3, "in"}};
    CompiledGraph rejected;
    REQUIRE_FALSE(compileNodeGraph(wrongType, rejected, &error));
}

TEST_CASE("exposed node parameters round-trip and prune stale entries") {
    NodeGraph graph;
    NodeGraphNode text;
    text.id = 1;
    text.type = "text";
    text.params = defaultParams(*findNodeType("text"));
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    graph.nodes = {text, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}};

    graph.setExposed(1, "size", true);
    graph.setExposed(1, "speed", true);
    graph.setExposed(1, "size", true);  // idempotent
    REQUIRE(graph.exposed.size() == 2);
    REQUIRE(graph.isExposed(1, "size"));
    graph.setExposed(1, "size", false);
    REQUIRE_FALSE(graph.isExposed(1, "size"));
    REQUIRE(graph.exposed.size() == 1);

    const NodeGraph decoded = NodeGraph::fromJson(graph.toJson());
    REQUIRE(decoded.exposed.size() == 1);
    REQUIRE(decoded.exposed[0].node == 1);
    REQUIRE(decoded.exposed[0].key == "speed");

    // Unknown nodes and parameters are dropped on load instead of breaking the clip panel.
    json raw = graph.toJson();
    raw["exposed"] = json::array({json{{"node", 1}, {"key", "size"}},
                                  json{{"node", 99}, {"key", "size"}},
                                  json{{"node", 1}, {"key", "nope"}}});
    const NodeGraph pruned = NodeGraph::fromJson(raw);
    REQUIRE(pruned.exposed.size() == 1);
    REQUIRE(pruned.exposed[0].key == "size");
}

TEST_CASE("text node carries text, font and motion parameters") {
    const NodeTypeSpec* spec = findNodeType("text");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Visual);
    REQUIRE(spec->category == NodeCategory::VisualSource);
    REQUIRE(spec->label == "Text");
    for (const NodePortSpec& port : spec->inputs)
        REQUIRE(port.type == NodePortType::Float);
    REQUIRE(spec->inputs.size() == 8); // 7 float params + generic Alpha
    REQUIRE(spec->outputs.size() == 1);
    REQUIRE(spec->outputs[0].type == NodePortType::Texture);

    // Projects saved while the node was called "typography" keep their text node.
    const json legacy = json{{"nodes", json::array({json{{"id", 1}, {"type", "typography"}}})}};
    const NodeGraph migrated = NodeGraph::fromJson(legacy);
    REQUIRE(migrated.nodes.size() == 1);
    REQUIRE(migrated.nodes[0].type == "text");

    const json defaults = defaultParams(*spec);
    REQUIRE(defaults["text"].is_string());
    REQUIRE(defaults["text"].get<std::string>() == "RONA");
    REQUIRE(defaults["font"].get<std::string>() == rona::platform_sources::kDefaultUiFont);
    REQUIRE(defaults["motion"].get<std::string>() == "none");
    REQUIRE(defaults["align"].get<std::string>() == "center");
    REQUIRE(defaults["size"].get<float>() == Catch::Approx(140.0f));
    REQUIRE(defaults["weight"].get<float>() == Catch::Approx(700.0f));
    REQUIRE(defaults["speed"].get<float>() == Catch::Approx(0.6f));
    REQUIRE_FALSE(defaults["bpm_sync"].get<bool>());

    // Edited text must survive the project round-trip.
    NodeGraph graph;
    NodeGraphNode type;
    type.id = 1;
    type.type = "text";
    type.params = defaults;
    type.params["text"] = "HALO\nDUNIA";
    type.params["motion"] = "wave";
    type.params["size"] = 96.0f;
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    graph.nodes = {type, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}};

    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(graph, compiled));
    const NodeGraph decoded = NodeGraph::fromJson(graph.toJson());
    REQUIRE(decoded.nodes[0].params["text"].get<std::string>() == "HALO\nDUNIA");
    REQUIRE(decoded.nodes[0].params["motion"].get<std::string>() == "wave");
    REQUIRE(decoded.nodes[0].params["size"].get<float>() == Catch::Approx(96.0f));
}

TEST_CASE("utility node modules evaluate timer and math functions") {
    using namespace rona::nodes;
    const json timer = json{{"mode", "seconds"}, {"speed", 2.0f}, {"offset", 1.0f},
                            {"length", 4.0f}};
    REQUIRE(evaluateTimerValue(3.0, 6.0, timer) == Catch::Approx(7.0f));
    json beats = timer;
    beats["mode"] = "beats";
    REQUIRE(evaluateTimerValue(3.0, 6.0, beats) == Catch::Approx(13.0f));
    json pingpong = timer;
    pingpong["mode"] = "pingpong";
    pingpong["speed"] = 1.0f;
    pingpong["offset"] = 0.0f;
    REQUIRE(evaluateTimerValue(3.0, 0.0, pingpong) == Catch::Approx(3.0f));
    REQUIRE(evaluateTimerValue(6.0, 0.0, pingpong) == Catch::Approx(2.0f));

    json op = json{{"op", "multiply"}, {"a", 2.0f}, {"b", 3.0f}, {"scale", 1.0f},
                   {"bias", 0.0f}};
    REQUIRE(evaluateMathOp(op, false, 0.0f, false, 0.0f) == Catch::Approx(6.0f));
    REQUIRE(evaluateMathOp(op, true, 4.0f, true, 2.5f) == Catch::Approx(10.0f));
    op["op"] = "sin";
    op["bias"] = 1.0f;
    REQUIRE(evaluateMathOp(op, true, 1.5707963f, false, 0.0f) == Catch::Approx(2.0f));
    op["op"] = "divide";
    op["bias"] = 0.0f;
    REQUIRE(evaluateMathOp(op, true, 5.0f, true, 0.0f) == Catch::Approx(0.0f));
    op["op"] = "lerp";
    op["scale"] = 0.25f;
    REQUIRE(evaluateMathOp(op, true, 0.0f, true, 8.0f) == Catch::Approx(2.0f));
    op["op"] = "clamp";
    op["scale"] = 1.0f;
    REQUIRE(evaluateMathOp(op, true, 9.0f, true, 4.0f) == Catch::Approx(4.0f));
}

TEST_CASE("node types are grouped by category with unique ids") {
    std::set<std::string> ids;
    std::set<NodeCategory> categories;
    int visualSources = 0, visualEffects = 0, visual3D = 0, audioInstruments = 0,
        audioEffects = 0;
    int utilities = 0, midi = 0;
    for (const NodeTypeSpec& spec : nodeTypeSpecs()) {
        REQUIRE(ids.insert(spec.type).second);
        if (spec.domain == NodeDomain::Visual) {
            REQUIRE((spec.category == NodeCategory::VisualSource ||
                     spec.category == NodeCategory::VisualEffect ||
                     spec.category == NodeCategory::Visual3D ||
                     spec.category == NodeCategory::Utility));
        } else {
            REQUIRE((spec.category == NodeCategory::AudioInstrument ||
                     spec.category == NodeCategory::AudioEffect ||
                     spec.category == NodeCategory::Utility ||
                     spec.category == NodeCategory::Midi));
        }
        categories.insert(spec.category);
        switch (spec.category) {
        case NodeCategory::VisualSource: ++visualSources; break;
        case NodeCategory::VisualEffect: ++visualEffects; break;
        case NodeCategory::Visual3D: ++visual3D; break;
        case NodeCategory::AudioInstrument: ++audioInstruments; break;
        case NodeCategory::AudioEffect: ++audioEffects; break;
        case NodeCategory::Utility: ++utilities; break;
        case NodeCategory::Midi: ++midi; break;
        }
    }
    REQUIRE(categories.size() == 7);
    // 26 built-in visual sources minus 6 hidden heavy nodes and 3 legacy fill nodes
    // (solid/gradient/checker unified into the visible color_field module).
    REQUIRE(visualSources == 23); // + pop_pattern, sticker_cutout, collage_patchwork, diagram_hud
    REQUIRE(visualEffects == 14); // + comic_ink print processor
    REQUIRE(visual3D == 14); // + 6 generative geometry modules (voxelize..mesh_ao)
    REQUIRE(audioInstruments == 12);
    REQUIRE(audioEffects == 8);
    REQUIRE(utilities == 13); // + Time Slider and FFT Audio utility modules
    REQUIRE(midi == 13);

    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::VisualSource)) == "VIS");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::VisualEffect)) == "VFX");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::Visual3D)) == "3D");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::AudioInstrument)) == "INST");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::AudioEffect)) == "AFX");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::Utility)) == "UTIL");
    REQUIRE(std::string(nodeCategoryLabel(NodeCategory::Midi)) == "MIDI");

    // The audio noise node used to share the visual one's id, so it could never resolve.
    REQUIRE(findNodeType("noise") != nullptr);
    REQUIRE(findNodeType("noise")->domain == NodeDomain::Visual);
    REQUIRE(findNodeType("noise")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("audio_noise") != nullptr);
    REQUIRE(findNodeType("audio_noise")->domain == NodeDomain::Audio);
    REQUIRE(findNodeType("audio_noise")->category == NodeCategory::AudioInstrument);

    // Visual sources vs visual FX, and audio instruments vs audio FX / utility.
    REQUIRE(findNodeType("solid")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("color_field") != nullptr);
    REQUIRE_FALSE(findNodeType("color_field")->hidden);
    REQUIRE(findNodeType("solid")->hidden);
    REQUIRE(findNodeType("gradient")->hidden);
    REQUIRE(findNodeType("checker")->hidden);
    REQUIRE(findNodeType("pattern")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("particle_morph")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("particle_render")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("audio_analyzer") != nullptr);
    REQUIRE(findNodeType("audio_analyzer")->category == NodeCategory::VisualSource);
    REQUIRE(findNodeType("audio_analyzer")->domain == NodeDomain::Visual);
    bool hasFrequencyOutput = false;
    for (const NodePortSpec& port : findNodeType("audio_analyzer")->outputs) {
        if (port.name == "frequency" && port.type == NodePortType::Float)
            hasFrequencyOutput = true;
    }
    REQUIRE(hasFrequencyOutput);
    REQUIRE(findNodeType("transform")->category == NodeCategory::VisualEffect);
    REQUIRE(findNodeType("blend")->category == NodeCategory::VisualEffect);
    REQUIRE(findNodeType("color_map")->category == NodeCategory::VisualEffect);
    for (const char* t : {"oscillator", "synth", "drum_synth", "drum_player",
                          "bassline_generator", "karplus_strong", "model_d", "metallic",
                          "wavetable"}) {
        INFO("audio instrument " << t);
        REQUIRE(findNodeType(t)->category == NodeCategory::AudioInstrument);
    }
    for (const char* t : {"filter", "gain", "granulator", "stutter", "reverb",
                          "multitap_delay", "pumper", "transient_shaper"}) {
        INFO("audio effect " << t);
        REQUIRE(findNodeType(t)->category == NodeCategory::AudioEffect);
    }
    for (const char* t : {"timer", "math_op", "envelope", "lfo", "audio_output",
                          "audio_analyze", "output", "frame", "container"}) {
        INFO("utility " << t);
        REQUIRE(findNodeType(t)->category == NodeCategory::Utility);
    }
    REQUIRE(findNodeType("midi_in")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("midi_layer")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("midi_layer")->domain == NodeDomain::Audio);
    REQUIRE(findNodeType("drum_sequencer")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("euclidean_sequencer")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("m185_sequencer")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("bouncing_balls")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("chorder")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("arpeggiator")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("note_echo")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("sequencer")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("midi_clip")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("midi_out")->category == NodeCategory::Midi);
    REQUIRE(findNodeType("midi_clock_out")->category == NodeCategory::Midi);
}


TEST_CASE("3D engine node specs are categorized and gated by the runtime switch") {
    setEngine3DEnabled(true);
    const NodeTypeSpec* render = findNodeType("render3d");
    REQUIRE(render != nullptr);
    REQUIRE(render->category == NodeCategory::Visual3D);
    REQUIRE(render->domain == NodeDomain::Visual);
    REQUIRE(render->outputs.size() == 1);
    REQUIRE(render->outputs[0].type == NodePortType::Texture);
    REQUIRE(render->inputs.size() >= 9);
    auto renderParam = [&](const char* key) -> const NodeParamSpec* {
        for (const NodeParamSpec& p : render->params)
            if (p.key == key) return &p;
        return nullptr;
    };
    const NodeParamSpec* renderMode = renderParam("render_mode");
    REQUIRE(renderMode != nullptr);
    REQUIRE(renderMode->choices.size() == 5);
    CHECK(renderMode->choices[0] == "legacy");
    CHECK(renderMode->choices[1] == "fast");
    CHECK(renderMode->choices[2] == "balanced");
    CHECK(renderMode->choices[3] == "cinematic");
    CHECK(renderMode->choices[4] == "custom");
    const NodeParamSpec* fogMode = renderParam("fog_mode");
    REQUIRE(fogMode != nullptr);
    CHECK(fogMode->choices.size() == 4);
    for (const char* key : {"shadow_bias", "fog_density", "ssao_strength", "bloom_intensity",
                            "dof_focus_distance", "post_vignette", "post_grain"}) {
        INFO("render3d param " << key);
        CHECK(renderParam(key) != nullptr);
    }

    const NodeTypeSpec* mesh = findNodeType("mesh_primitive");
    REQUIRE(mesh != nullptr);
    REQUIRE(mesh->outputs[0].type == NodePortType::Mesh);
    const NodeTypeSpec* gltfMesh = findNodeType("gltf_mesh");
    REQUIRE(gltfMesh != nullptr);
    REQUIRE(gltfMesh->category == NodeCategory::Visual3D);
    REQUIRE(gltfMesh->outputs.size() == 2);
    REQUIRE(gltfMesh->outputs[0].type == NodePortType::Mesh);
    REQUIRE(gltfMesh->outputs[1].name == "material");
    REQUIRE(gltfMesh->outputs[1].type == NodePortType::Material);
    const NodeTypeSpec* mat3d = findNodeType("material3d");
    REQUIRE(mat3d != nullptr);
    bool hasBaseInput = false;
    bool hasTextureInput = false;
    for (const NodePortSpec& port : mat3d->inputs) {
        if (port.name == "base" && port.type == NodePortType::Material) hasBaseInput = true;
        if (port.name == "texture" && port.type == NodePortType::Texture) hasTextureInput = true;
    }
    REQUIRE(hasBaseInput);
    REQUIRE(hasTextureInput);
    const auto matParams = defaultParams(*mat3d);
    for (const char* key : {"override_color", "override_metallic", "override_roughness",
                            "override_emission", "override_opacity", "override_unlit"})
        REQUIRE(matParams.contains(key));
    REQUIRE(mat3d->outputs[0].type == NodePortType::Material);
    REQUIRE(findNodeType("geo3d")->outputs[0].type == NodePortType::Geometry);
    REQUIRE(findNodeType("camera3d")->outputs[0].type == NodePortType::Camera);
    REQUIRE(findNodeType("light3d")->outputs[0].type == NodePortType::Light);
    const NodeTypeSpec* instancer = findNodeType("geo_instancer3d");
    REQUIRE(instancer != nullptr);
    REQUIRE(instancer->category == NodeCategory::Visual3D);
    bool hasGeometryInput = false;
    for (const NodePortSpec& port : instancer->inputs)
        if (port.name == "geometry" && port.type == NodePortType::Geometry)
            hasGeometryInput = true;
    REQUIRE(hasGeometryInput);
    REQUIRE(instancer->outputs[0].type == NodePortType::Geometry);

    // Track A/B ports and parameters: non-uniform scale, eight geometry/light slots,
    // shadow, environment/IBL, MSAA and tone mapping.
    const auto geoParams = defaultParams(*findNodeType("geo3d"));
    for (const char* key : {"scale_x", "scale_y", "scale_z"}) REQUIRE(geoParams.contains(key));
    const auto lightParams = defaultParams(*findNodeType("light3d"));
    REQUIRE(lightParams.contains("cast_shadow"));
    const auto renderParams = defaultParams(*render);
    for (const char* key : {"shadows", "shadow_strength", "environment_background",
                            "environment_intensity", "environment_rotation", "msaa",
                            "tone_map"})
        REQUIRE(renderParams.contains(key));
    int geoInputs = 0, lightInputs = 0;
    bool hasEnvironment = false;
    for (const NodePortSpec& port : render->inputs) {
        if (port.name.rfind("geo", 0) == 0) ++geoInputs;
        if (port.name.rfind("light", 0) == 0) ++lightInputs;
        if (port.name == "environment" && port.type == NodePortType::Texture)
            hasEnvironment = true;
    }
    REQUIRE(geoInputs == 8);
    REQUIRE(lightInputs == 8);
    REQUIRE(hasEnvironment);

    // Every 3D module sits in the 3D category and wires up as a typed graph.
    for (const char* type : {"mesh_primitive", "gltf_mesh", "material3d", "geo3d",
                             "geo_instancer3d", "camera3d", "light3d", "render3d"}) {
        INFO("3D node " << type);
        REQUIRE(findNodeType(type) != nullptr);
        REQUIRE(findNodeType(type)->category == NodeCategory::Visual3D);
        REQUIRE(findNodeType(type)->domain == NodeDomain::Visual);
    }
    auto makeNode = [](uint32_t id, const std::string& type) {
        NodeGraphNode node;
        node.id = id;
        node.type = type;
        if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
        return node;
    };
    NodeGraph graph;
    graph.nodes = {makeNode(1, "gltf_mesh"),       makeNode(2, "material3d"),
                   makeNode(3, "geo3d"),           makeNode(4, "camera3d"),
                   makeNode(5, "light3d"),         makeNode(6, "render3d"),
                   makeNode(7, "blend"),           makeNode(8, "output"),
                   makeNode(9, "geo_instancer3d")};
    graph.cables = {NodeGraphCable{1, "material", 2, "base"},
                    NodeGraphCable{2, "out", 3, "material"},
                    NodeGraphCable{1, "out", 3, "mesh"},
                    NodeGraphCable{3, "out", 9, "geometry"},
                    NodeGraphCable{9, "out", 6, "geo1"},
                    NodeGraphCable{4, "out", 6, "camera"},
                    NodeGraphCable{5, "out", 6, "light1"},
                    NodeGraphCable{6, "out", 7, "a"},
                    NodeGraphCable{7, "out", 8, "in"}};
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    REQUIRE(error.empty());
    REQUIRE(compiled.order.size() == 9);
    REQUIRE_FALSE(nodeGraphIsStatic(graph));

    auto visibleContains3D = [] {
        for (const NodeTypeSpec& spec : nodeTypeSpecs())
            if (spec.category == NodeCategory::Visual3D) return true;
        return false;
    };
    REQUIRE(visibleContains3D());
    setEngine3DEnabled(false);
    REQUIRE_FALSE(visibleContains3D());
    // Legacy graphs still resolve/compile 3D nodes while the engine is disabled.
    REQUIRE(findNodeType("render3d") != nullptr);
    setEngine3DEnabled(true);
    REQUIRE(visibleContains3D());
}

TEST_CASE("image node feeds pictures into the graph") {
    const NodeTypeSpec* spec = findNodeType("image");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Visual);
    REQUIRE(spec->inputs.size() == 1); // generic Alpha modulation input
    REQUIRE(spec->inputs[0].name == "alpha");
    REQUIRE(spec->outputs.size() == 1);
    REQUIRE(spec->outputs[0].type == NodePortType::Texture);

    const json defaults = defaultParams(*spec);
    REQUIRE(defaults["fit"].get<std::string>() == "cover");

    NodeGraph graph;
    NodeGraphNode image;
    image.id = 1;
    image.type = "image";
    image.params = defaults;
    image.data = json{{"path", "C:/pictures/a.png"}};
    NodeGraphNode morph;
    morph.id = 2;
    morph.type = "particle_morph";
    morph.params = defaultParams(*findNodeType("particle_morph"));
    NodeGraphNode output;
    output.id = 3;
    output.type = "output";
    graph.nodes = {image, morph, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "a"}, NodeGraphCable{2, "out", 3, "in"}};

    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.order.size() == 3);
    REQUIRE(compiled.inputs[1]["a"] == 0);

    const NodeGraph decoded = NodeGraph::fromJson(graph.toJson());
    REQUIRE(decoded.nodes[0].data["path"].get<std::string>() == "C:/pictures/a.png");
}

TEST_CASE("particle morph node exposes the module parameters") {
    const NodeTypeSpec* spec = findNodeType("particle_morph");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->domain == NodeDomain::Visual);
    REQUIRE(spec->inputs.size() == 14);
    REQUIRE(spec->inputs[0].name == "a");
    REQUIRE(spec->inputs[0].type == NodePortType::Texture);
    REQUIRE(spec->inputs[1].name == "b");
    REQUIRE(spec->inputs[1].type == NodePortType::Texture);
    for (size_t i = 2; i < spec->inputs.size(); ++i)
        REQUIRE(spec->inputs[i].type == NodePortType::Float);
    REQUIRE(spec->outputs.size() == 1);
    REQUIRE(spec->outputs[0].type == NodePortType::Texture);

    const json defaults = defaultParams(*spec);
    for (const char* key : {"particles", "size", "blow", "kick", "gather", "depth", "angle",
                            "travel", "speed", "glow", "seed", "backdrop_opacity"})
        REQUIRE(defaults.contains(key));
    REQUIRE(defaults["blow"].get<float>() == Catch::Approx(80.0f));
    REQUIRE(defaults["kick"].get<float>() == Catch::Approx(99.0f));
    REQUIRE(defaults["gather"].get<float>() == Catch::Approx(33.0f));
    REQUIRE(defaults["depth"].get<float>() == Catch::Approx(80.0f));
    REQUIRE(defaults["angle"].get<float>() == Catch::Approx(99.0f));
    REQUIRE(defaults["travel"].get<std::string>() == "nearest");
    REQUIRE(defaults["density"].get<std::string>() == "dense");

    for (const char* key : {"trackers", "hairline", "planes", "lines"})
        REQUIRE(defaults[key].is_boolean());
    REQUIRE(defaults["trackers"].get<bool>());
    REQUIRE(defaults["hairline"].get<bool>());
    REQUIRE(defaults["planes"].get<bool>());
    REQUIRE(defaults["lines"].get<bool>());
    REQUIRE_FALSE(defaults["ruler"].get<bool>());

    NodeGraph graph;
    NodeGraphNode morph;
    morph.id = 1;
    morph.type = "particle_morph";
    morph.params = defaults;
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    graph.nodes = {morph, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}};
    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.order.size() == 2);

    const NodeGraph decoded = NodeGraph::fromJson(graph.toJson());
    REQUIRE(decoded.nodes.size() == 2);
    REQUIRE(decoded.nodes[0].params["planes"].get<bool>());
    REQUIRE(decoded.nodes[0].params["travel"].get<std::string>() == "nearest");
}

TEST_CASE("node graph round-trips, compiles and rejects invalid cables") {
    NodeGraph graph;
    NodeGraphNode solid;
    solid.id = 1;
    solid.type = "solid";
    solid.x = 10.0f;
    solid.y = 20.0f;
    solid.width = 300.0f;
    solid.height = 160.0f;
    solid.params = json{{"color", "#FF0000"}};
    solid.data = json{{"notes", json::array({json{{"pitch", 60}, {"start", 0.0},
                                                  {"length", 1.0}, {"velocity", 0.8}}})}};
    NodeGraphNode blend;
    blend.id = 2;
    blend.type = "blend";
    blend.x = 200.0f;
    blend.y = 20.0f;
    NodeGraphNode output;
    output.id = 3;
    output.type = "output";
    output.x = 400.0f;
    output.y = 20.0f;
    graph.nodes = {solid, blend, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "a"}, NodeGraphCable{2, "out", 3, "in"}};
    graph.view.pan_x = 123.5f;
    graph.view.pan_y = -45.0f;
    graph.view.zoom = 1.75f;

    const json encoded = graph.toJson();
    const NodeGraph decoded = NodeGraph::fromJson(encoded);
    REQUIRE(decoded.nodes.size() == 3);
    REQUIRE(decoded.cables.size() == 2);
    REQUIRE(decoded.view.pan_x == Catch::Approx(123.5f));
    REQUIRE(decoded.view.pan_y == Catch::Approx(-45.0f));
    REQUIRE(decoded.view.zoom == Catch::Approx(1.75f));
    REQUIRE(decoded.findNode(2)->type == "blend");
    REQUIRE(decoded.nextNodeId() == 4);
    REQUIRE(decoded.findNode(1)->width == Catch::Approx(300.0f));
    REQUIRE(decoded.findNode(1)->height == Catch::Approx(160.0f));
    REQUIRE(decoded.findNode(1)->data["notes"].size() == 1);

    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(decoded, compiled));
    REQUIRE(compiled.order.size() == 3);
    REQUIRE(compiled.inputs[1]["a"] == 0);
    REQUIRE(compiled.inputs[2]["in"] == 1);

    NodeGraph midi;
    NodeGraphNode midiClip;
    midiClip.id = 1;
    midiClip.type = "midi_clip";
    NodeGraphNode audioOut;
    audioOut.id = 2;
    audioOut.type = "audio_output";
    midi.nodes = {midiClip, audioOut};
    midi.cables = {NodeGraphCable{1, "audio", 2, "in"}};
    REQUIRE(compileNodeGraph(midi, compiled));
    midi.cables = {NodeGraphCable{1, "midi", 2, "in"}};
    REQUIRE_FALSE(compileNodeGraph(midi, compiled));

    NodeGraph cyclic = decoded;
    cyclic.cables.push_back(NodeGraphCable{3, "out", 1, "in"});
    REQUIRE_FALSE(compileNodeGraph(cyclic, compiled));

    NodeGraph wrongType;
    NodeGraphNode lfo;
    lfo.id = 1;
    lfo.type = "lfo";
    NodeGraphNode outNode;
    outNode.id = 2;
    outNode.type = "output";
    wrongType.nodes = {lfo, outNode};
    wrongType.cables = {NodeGraphCable{1, "out", 2, "in"}};
    REQUIRE_FALSE(compileNodeGraph(wrongType, compiled));

    NodeGraph unknownPort = decoded;
    unknownPort.cables.clear();
    unknownPort.cables.push_back(NodeGraphCable{1, "nope", 3, "in"});
    REQUIRE_FALSE(compileNodeGraph(unknownPort, compiled));

    const NodeGraph defaultGraph = NodeGraph::createDefault();
    REQUIRE(compileNodeGraph(defaultGraph, compiled));
    REQUIRE(findNodeType("oscillator") != nullptr);
    REQUIRE(defaultParams(*findNodeType("oscillator")).contains("freq"));

    // A hand-edited or corrupted graph must be ignored, not throw.
    const NodeGraph malformed = NodeGraph::fromJson(
        json{{"version", "one"},
             {"nodes", json::array({json{{"id", "x"}, {"type", 3}}})},
             {"cables", json::array({json{{"from", "a"}, {"to", nullptr}}})}});
    REQUIRE(malformed.nodes.empty());
    REQUIRE(malformed.cables.empty());
}

TEST_CASE("MIDI file import flattens notes to the project beat grid") {
    std::vector<uint8_t> bytes = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 12,
        0x00, 0x90, 60, 100,  // note on C4 at beat 0
        0x60, 0x80, 60, 0,    // note off after 96 ticks = 1 beat
        0x00, 0xFF, 0x2F, 0x00};
    MidiSong song;
    std::string error;
    REQUIRE(parseMidiBytes(bytes.data(), bytes.size(), song, &error));
    REQUIRE(song.notes.size() == 1);
    REQUIRE(song.notes[0].pitch == 60);
    REQUIRE(song.notes[0].start == Catch::Approx(0.0));
    REQUIRE(song.notes[0].length == Catch::Approx(1.0));
    REQUIRE(song.notes[0].velocity == 100);
    REQUIRE(song.lengthBeats == Catch::Approx(1.0));

    // Running status: a second note-on without repeating 0x90, then note-off.
    std::vector<uint8_t> running = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 17,
        0x00, 0x90, 60, 100, 0x00, 64, 90, 0x60, 60, 0, 0x00, 64, 0,
        0x00, 0xFF, 0x2F, 0x00};
    REQUIRE(parseMidiBytes(running.data(), running.size(), song, &error));
    REQUIRE(song.notes.size() == 2);
    REQUIRE(song.notes[0].pitch == 60);
    REQUIRE(song.notes[1].pitch == 64);
    REQUIRE(song.notes[1].start == Catch::Approx(0.0));

    REQUIRE_FALSE(parseMidiBytes(nullptr, 0, song, &error));
}

TEST_CASE("node graph source settings survive project save/load") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-node-graph-project";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path project = dir / "nodes.rona";

    Composition comp = Composition::create_default();
    Clip clip;
    clip.id = 91;
    clip.name = "Nodes";
    clip.source = json{{"type", "obs"},
                       {"id", "rona_nodes"},
                       {"settings",
                        json{{"graph", NodeGraph::createDefault().toJson()},
                             {"width", 640},
                             {"height", 360}}}};
    comp.layers[0].clips[0] = clip;

    const auto saved = saveProject(project.string(), comp);
    REQUIRE(saved.ok);

    Composition loaded;
    const auto result = loadProject(project.string(), loaded);
    REQUIRE(result.ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    const json& source = loaded.layers[0].clips[0]->source;
    REQUIRE(source.value("id", std::string()) == "rona_nodes");
    const json& settings = source["settings"];
    REQUIRE(settings["graph"].is_object());
    const NodeGraph graph = NodeGraph::fromJson(settings["graph"]);
    // Default pipeline: source -> transform -> output.
    REQUIRE(graph.nodes.size() == 3);
    REQUIRE(graph.cables.size() == 2);
    REQUIRE(graph.findNode(1)->type == "color_field");
    REQUIRE(graph.findNode(3)->type == "transform");
    REQUIRE(settings.value("width", 0) == 640);
}

TEST_CASE("column trigger honours the layer never-ignore override") {
    // Layer determined (0): the clip's own flag decides.
    REQUIRE(columnTriggerApplies(0, false));
    REQUIRE_FALSE(columnTriggerApplies(0, true));
    // Layer ignores: handled by the caller, but the helper must never force a clip on.
    REQUIRE(columnTriggerApplies(1, false));
    REQUIRE_FALSE(columnTriggerApplies(1, true));
    // Never ignore (2): a clip that asked to be skipped still launches.
    REQUIRE(columnTriggerApplies(2, false));
    REQUIRE(columnTriggerApplies(2, true));
}

TEST_CASE("in-graph Float parameter ports compile LFO/Envelope cables and mark graph animated") {
    const NodeTypeSpec* shapeSpec = findNodeType("shape");
    REQUIRE(shapeSpec != nullptr);
    REQUIRE(shapeSpec->inputs.size() == 2);
    REQUIRE(shapeSpec->inputs[0].name == "size");
    REQUIRE(shapeSpec->inputs[1].name == "alpha");
    REQUIRE(shapeSpec->inputs[0].type == NodePortType::Float);

    const NodeTypeSpec* transformSpec = findNodeType("transform");
    REQUIRE(transformSpec != nullptr);
    REQUIRE(transformSpec->inputs.size() == 9);
    REQUIRE(transformSpec->inputs[0].name == "in");
    REQUIRE(transformSpec->inputs[0].type == NodePortType::Texture);
    REQUIRE(transformSpec->inputs[4].name == "rotation");
    REQUIRE(transformSpec->inputs[4].type == NodePortType::Float);
    REQUIRE(transformSpec->inputs[5].name == "scale_x");
    REQUIRE(transformSpec->inputs[7].name == "anchor_x");

    NodeGraph graph;
    NodeGraphNode lfo;
    lfo.id = 1;
    lfo.type = "lfo";
    lfo.params = defaultParams(*findNodeType("lfo"));

    NodeGraphNode shape;
    shape.id = 2;
    shape.type = "shape";
    shape.params = defaultParams(*shapeSpec);

    NodeGraphNode transform;
    transform.id = 3;
    transform.type = "transform";
    transform.params = defaultParams(*transformSpec);

    NodeGraphNode output;
    output.id = 4;
    output.type = "output";

    graph.nodes = {lfo, shape, transform, output};
    graph.cables = {NodeGraphCable{1, "out", 2, "size"},
                    NodeGraphCable{1, "out", 3, "rotation"},
                    NodeGraphCable{2, "out", 3, "in"},
                    NodeGraphCable{3, "out", 4, "in"}};

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    REQUIRE(error.empty());
    REQUIRE(compiled.inputs[1]["size"] == 0);
    REQUIRE(compiled.inputs[2]["rotation"] == 0);
    REQUIRE(compiled.inputs[2]["in"] == 1);
    REQUIRE_FALSE(nodeGraphIsStatic(graph));

    // A Texture output still cannot plug into a Float parameter port.
    NodeGraph invalid = graph;
    invalid.cables.push_back(NodeGraphCable{2, "out", 3, "scale"});
    REQUIRE_FALSE(compileNodeGraph(invalid, compiled, &error));
}

TEST_CASE("MIDI clip scale library includes Arabic, Persian and Indian 12-TET scales") {
    struct ExpectedScale {
        const char* name;
        std::set<int> degrees;
    };
    const ExpectedScale expected[] = {
        {"Maqam Hijaz", {0, 1, 4, 5, 7, 8, 10}},
        {"Maqam Nahawand", {0, 2, 3, 5, 7, 8, 11}},
        {"Maqam Kurd", {0, 1, 3, 5, 7, 8, 10}},
        {"Maqam Bayati", {0, 2, 3, 5, 7, 8, 10}},
        {"Dastgah Shur", {0, 1, 3, 5, 7, 8, 10}},
        {"Dastgah Mahur", {0, 2, 4, 5, 7, 9, 11}},
        {"Dastgah Chahargah", {0, 2, 4, 5, 7, 8, 11}},
        {"Raga Bhairav", {0, 1, 4, 5, 7, 8, 11}},
        {"Raga Bhairavi", {0, 1, 3, 5, 7, 8, 10}},
        {"Raga Yaman", {0, 2, 4, 6, 7, 9, 11}},
        {"Raga Bhupali", {0, 2, 4, 7, 9}},
        {"Raga Kafi", {0, 2, 3, 5, 7, 9, 10}},
        {"Raga Kirwani", {0, 2, 3, 5, 7, 8, 11}},
    };
    REQUIRE(midiClipScaleCount() == 25);
    for (const ExpectedScale& e : expected) {
        int found = -1;
        for (int s = 0; s < midiClipScaleCount(); ++s) {
            if (std::string(midiClipScaleName(s)) == e.name) {
                found = s;
                break;
            }
        }
        INFO("scale " << e.name);
        REQUIRE(found >= 0);
        const std::vector<int> degrees = midiClipScaleDegrees(found);
        REQUIRE(std::set<int>(degrees.begin(), degrees.end()) == e.degrees);
        for (int pc = 0; pc < 12; ++pc) {
            const int root = 2; // D
            const int pitch = root + 12 + pc;
            if (e.degrees.count(pc)) {
                REQUIRE(isPitchInMidiClipScale(pitch, root, found));
                REQUIRE(snapPitchToMidiClipScale(pitch, root, found) == pitch);
            } else {
                const int snapped = snapPitchToMidiClipScale(pitch, root, found);
                REQUIRE(isPitchInMidiClipScale(snapped, root, found));
            }
        }
    }
}

TEST_CASE("MIDI clip scale library includes audited Javanese slendro and pelog laras") {
    // Audited against PAN Gamelan Studio (pangamelanid-bit.github.io/studio.html):
    // Slendro = 1,2,3,5,6; Pelog = 1..7; Pelog Bem = 1..6 (no 7); Pelog Barang = 2..7 (7
    // replaces 1). Masks are the 12-TET realization of the web app's measured tunings.
    struct ExpectedScale {
        const char* name;
        std::set<int> degrees;
    };
    const ExpectedScale expected[] = {
        {"Pelog", {0, 1, 3, 6, 7, 8, 9}},
        {"Slendro", {0, 2, 5, 7, 10}},
        {"Pelog Bem", {0, 1, 3, 6, 7, 8}},
        {"Pelog Barang", {1, 3, 6, 7, 8, 9}},
    };
    REQUIRE(midiClipScaleCount() == 25);
    for (const ExpectedScale& e : expected) {
        int found = -1;
        for (int s = 0; s < midiClipScaleCount(); ++s) {
            if (std::string(midiClipScaleName(s)) == e.name) {
                found = s;
                break;
            }
        }
        INFO("scale " << e.name);
        REQUIRE(found >= 0);
        const std::vector<int> degrees = midiClipScaleDegrees(found);
        REQUIRE(std::set<int>(degrees.begin(), degrees.end()) == e.degrees);
    }

    REQUIRE(parseSequencerScale("pelog") == SequencerScale::Pelog);
    REQUIRE(parseSequencerScale("Slendro") == SequencerScale::Slendro);
    REQUIRE(parseSequencerScale("pelog_bem") == SequencerScale::PelogBem);
    REQUIRE(parseSequencerScale("Pelog Bem") == SequencerScale::PelogBem);
    REQUIRE(parseSequencerScale("pelog_barang") == SequencerScale::PelogBarang);
    REQUIRE(parseSequencerScale("PelogBarang") == SequencerScale::PelogBarang);
    REQUIRE(std::string(sequencerScaleName(SequencerScale::PelogBem)) == "pelog_bem");
    REQUIRE(std::string(sequencerScaleName(SequencerScale::PelogBarang)) == "pelog_barang");
}

TEST_CASE("sequencer scale quantizer supports western and pelog/slendro scales") {
    // Pelog (root C = 0): audited 7-tone degrees {0, 1, 3, 6, 7, 8, 9}
    const std::set<int> pelogDegrees = {0, 1, 3, 6, 7, 8, 9};
    for (int i = 0; i <= 20; ++i) {
        const float norm = static_cast<float>(i) / 20.0f;
        const int16_t note = quantizePitchToScale(norm, 60, 72, 0, SequencerScale::Pelog);
        REQUIRE(note >= 60);
        REQUIRE(note <= 72);
        REQUIRE(pelogDegrees.count((note - 60) % 12) == 1);
    }

    // Pelog Bem (no 7) and Pelog Barang (7 replaces 1), root C = 0
    const std::set<int> pelogBemDegrees = {0, 1, 3, 6, 7, 8};
    const std::set<int> pelogBarangDegrees = {1, 3, 6, 7, 8, 9};
    for (int i = 0; i <= 20; ++i) {
        const float norm = static_cast<float>(i) / 20.0f;
        const int16_t bem =
            quantizePitchToScale(norm, 60, 72, 0, SequencerScale::PelogBem);
        REQUIRE(pelogBemDegrees.count((bem - 60) % 12) == 1);
        const int16_t barang =
            quantizePitchToScale(norm, 60, 72, 0, SequencerScale::PelogBarang);
        REQUIRE(pelogBarangDegrees.count((barang - 60) % 12) == 1);
    }

    // Slendro (root D = 2): degrees {0, 2, 5, 7, 10} relative to root 2
    const std::set<int> slendroDegrees = {0, 2, 5, 7, 10};
    for (int i = 0; i <= 20; ++i) {
        const float norm = static_cast<float>(i) / 20.0f;
        const int16_t note = quantizePitchToScale(norm, 50, 74, 2, SequencerScale::Slendro);
        REQUIRE(note >= 50);
        REQUIRE(note <= 74);
        const int deg = ((note - 2) % 12 + 12) % 12;
        REQUIRE(slendroDegrees.count(deg) == 1);
    }

    // Custom 12-bit mask: only root (0) andfifth (7)
    const uint16_t fifthsMask = (1u << 0) | (1u << 7);
    for (int i = 0; i <= 10; ++i) {
        const int16_t note =
            quantizePitchToScale(static_cast<float>(i) / 10.0f, 48, 60, 0,
                                 SequencerScale::Custom, fifthsMask);
        const int deg = note % 12;
        REQUIRE((deg == 0 || deg == 7));
    }
}

TEST_CASE("sequencer schedules ratchets, pairs voice_id NoteOffs, and cleans up on stop") {
    MidiSequencerEngine engine;
    SequencerConfig cfg;
    cfg.mode = SequencerMode::Experimental;
    cfg.pad_x = 1.0f;
    cfg.pad_y = 1.0f;
    cfg.probability = 1.0f;
    cfg.max_ratchet = 4;
    cfg.steps = 16;
    cfg.cc_throttle_ticks = 48;
    engine.configure(cfg);

    ClockContext clock;
    clock.bpm = 120.0;
    clock.ppq = 960;
    clock.is_playing = true;

    std::array<ScheduledMidiEvent, 128> events{};
    ModulationPacket mod{};
    // Evaluate 4 full 16th steps (4 * 240 = 960 ticks = 1 beat)
    const size_t count =
        engine.evaluateTickRange(clock, 0, 960, events.data(), events.size(), &mod);
    REQUIRE(count > 0);
    REQUIRE(mod.midi_cc == cfg.midi_cc);

    std::set<uint32_t> noteOnVoices;
    std::set<uint32_t> noteOffVoices;
    size_t ccCount = 0;
    for (size_t i = 0; i < count; ++i) {
        if (events[i].type == ScheduledMidiEvent::Type::NoteOn) {
            REQUIRE(events[i].voice_id > 0);
            noteOnVoices.insert(events[i].voice_id);
        } else if (events[i].type == ScheduledMidiEvent::Type::NoteOff) {
            REQUIRE(events[i].voice_id > 0);
            noteOffVoices.insert(events[i].voice_id);
        } else if (events[i].type == ScheduledMidiEvent::Type::ControlChange) {
            ++ccCount;
        }
    }
    REQUIRE(!noteOnVoices.empty());
    // CC throttling limits CC packets to at most 1 per step boundary
    REQUIRE(ccCount <= 4);

    // Stopping transport must immediately flush any remaining active voices so no stuck notes survive.
    clock.is_playing = false;
    std::array<ScheduledMidiEvent, 64> flushEvents{};
    const size_t flushed =
        engine.evaluateTickRange(clock, 960, 1200, flushEvents.data(), flushEvents.size(), &mod);
    for (size_t i = 0; i < flushed; ++i) {
        REQUIRE(flushEvents[i].type == ScheduledMidiEvent::Type::NoteOff);
        noteOffVoices.insert(flushEvents[i].voice_id);
    }
    REQUIRE(engine.activeVoiceCount() == 0);
    for (uint32_t vid : noteOnVoices) {
        REQUIRE(noteOffVoices.count(vid) == 1);
    }
}

TEST_CASE("sequencer real-time mode switching and lock/freeze preserve locked lanes") {
    MidiSequencerEngine engine;
    SequencerConfig cfg;
    cfg.mode = SequencerMode::Drum;
    cfg.seed = 42;
    cfg.pad_x = 0.65f;
    cfg.pad_y = 0.45f;
    cfg.probability = 1.0f;
    engine.configure(cfg);

    std::array<bool, 16> drumActive{};
    std::array<float, 16> drumMod{};
    for (uint32_t s = 0; s < 16; ++s) {
        const StepSignal sig = engine.stepAt(s);
        drumActive[s] = sig.active;
        drumMod[s] = sig.mod_value;
    }

    // Lock Rhythm and Modulation, then switch mode to Bassline and Melody and change seed.
    cfg.lock_rhythm = true;
    cfg.lock_mod = true;
    cfg.lock_pitch = false;
    cfg.mode = SequencerMode::Bassline;
    cfg.scale = SequencerScale::Pelog;
    cfg.seed = 999;
    engine.configure(cfg);

    for (uint32_t s = 0; s < 16; ++s) {
        const StepSignal sig = engine.stepAt(s);
        REQUIRE(sig.active == drumActive[s]);
        REQUIRE(sig.mod_value == Catch::Approx(drumMod[s]));
    }

    // Switch to Melody mode while keeping Rhythm locked and unlocking Mod
    cfg.lock_mod = false;
    cfg.mode = SequencerMode::Melody;
    cfg.scale = SequencerScale::Slendro;
    cfg.pitch_min = 60;
    cfg.pitch_max = 84;
    engine.configure(cfg);

    for (uint32_t s = 0; s < 16; ++s) {
        const StepSignal sig = engine.stepAt(s);
        REQUIRE(sig.active == drumActive[s]);
        REQUIRE(sig.midi_note >= 60);
        REQUIRE(sig.midi_note <= 84);
    }
}

TEST_CASE("sequencer node compiles with MIDI, Float modulation, and Audio cables") {
    const NodeTypeSpec* seqSpec = findNodeType("sequencer");
    REQUIRE(seqSpec != nullptr);
    REQUIRE(seqSpec->domain == NodeDomain::Audio);
    REQUIRE(seqSpec->category == NodeCategory::Midi);

    NodeGraph graph;
    NodeGraphNode seq;
    seq.id = 1;
    seq.type = "sequencer";
    seq.params = defaultParams(*seqSpec);

    NodeGraphNode synth;
    synth.id = 2;
    synth.type = "synth";
    synth.params = defaultParams(*findNodeType("synth"));

    NodeGraphNode audOut;
    audOut.id = 3;
    audOut.type = "audio_output";
    audOut.params = defaultParams(*findNodeType("audio_output"));

    NodeGraphNode shape;
    shape.id = 4;
    shape.type = "shape";
    shape.params = defaultParams(*findNodeType("shape"));

    NodeGraphNode out;
    out.id = 5;
    out.type = "output";

    graph.nodes = {seq, synth, audOut, shape, out};
    graph.cables = {NodeGraphCable{1, "midi", 2, "in"},
                    NodeGraphCable{2, "out", 3, "in"},
                    NodeGraphCable{1, "mod", 4, "size"},
                    NodeGraphCable{4, "out", 5, "in"}};

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    REQUIRE(error.empty());
    REQUIRE_FALSE(nodeGraphIsStatic(graph));
}

TEST_CASE("poly synth and drum synth engines render audio triggered by sequencer events") {
    MidiSequencerEngine seq;
    SequencerConfig seqCfg;
    seqCfg.mode = SequencerMode::Drum;
    seqCfg.pad_x = 0.85f;
    seqCfg.pad_y = 0.65f;
    seqCfg.probability = 1.0f;
    seqCfg.max_ratchet = 3;
    seq.configure(seqCfg);

    ClockContext clock;
    clock.bpm = 128.0;
    clock.ppq = 960;
    clock.is_playing = true;

    std::array<ScheduledMidiEvent, 128> events{};
    const size_t evCount = seq.evaluateTickRange(clock, 0, 960, events.data(), events.size());
    REQUIRE(evCount > 0);

    std::vector<SampleMidiEvent> sampleEvents;
    for (size_t i = 0; i < evCount; ++i) {
        const uint32_t offset =
            static_cast<uint32_t>(std::min<uint64_t>(1023u, (events[i].execute_tick * 1024u) / 960u));
        sampleEvents.push_back(SampleMidiEvent{offset, events[i]});
    }

    // 1. Test DrumSynthEngine across all 4 kits (analog_808, punch_909, industrial, gamelan_perc)
    for (DrumKitKind kit : {DrumKitKind::Analog808, DrumKitKind::Punch909,
                            DrumKitKind::Industrial, DrumKitKind::GamelanPerc}) {
        DrumSynthEngine drum;
        DrumSynthConfig drumCfg;
        drumCfg.kit = kit;
        drum.configure(drumCfg);

        std::vector<float> audio(1024, 0.0f);
        drum.renderBlock(48000.0f, sampleEvents.data(), sampleEvents.size(), audio.data(),
                         audio.size());
        float peak = 0.0f;
        for (float s : audio) peak = std::max(peak, std::fabs(s));
        REQUIRE(peak > 0.05f);
        REQUIRE(peak <= 1.0f);
        REQUIRE(drum.lastEnvelope() > 0.0f);
    }

    // 2. TestClosed Hat (42) choking Open Hat (46)
    {
        DrumSynthEngine drum;
        ScheduledMidiEvent openHat{};
        openHat.type = ScheduledMidiEvent::Type::NoteOn;
        openHat.data1 = 46;
        openHat.data2 = 120;
        drum.triggerEvent(openHat);
        REQUIRE(drum.padEnvelope(3) > 0.5f);

        ScheduledMidiEvent closedHat{};
        closedHat.type = ScheduledMidiEvent::Type::NoteOn;
        closedHat.data1 = 42;
        closedHat.data2 = 110;
        drum.triggerEvent(closedHat);
        REQUIRE(drum.padEnvelope(3) == Catch::Approx(0.0f));
        REQUIRE(drum.padEnvelope(2) > 0.5f);
    }

    // 3. Test PolySynthEngine (Bassline / Melody / FM Bell with voice_id NoteOff & CC 74 cutoff)
    {
        PolySynthEngine synth;
        PolySynthConfig synthCfg;
        synthCfg.wave = SynthWave::SuperSaw;
        synthCfg.cutoff = 1800.0f;
        synthCfg.resonance = 0.55f;
        synthCfg.env_mod = 0.70f;
        synth.configure(synthCfg);

        std::vector<float> audio(1024, 0.0f);
        synth.renderBlock(48000.0f, sampleEvents.data(), sampleEvents.size(), audio.data(),
                          audio.size());
        float peak = 0.0f;
        for (float s : audio) peak = std::max(peak, std::fabs(s));
        REQUIRE(peak > 0.02f);
        REQUIRE(peak <= 1.0f);

        synth.allNotesOff();
        for (int i = 0; i < 16000; ++i) synth.renderSample(48000.0f);
        REQUIRE(synth.activeVoiceCount() == 0);
    }
}

TEST_CASE("drum_visual source family builds a complete beat-reactive audiovisual node graph") {
    const SourceFamily* drumVis = findSourceFamily("drum_visual");
    REQUIRE(drumVis != nullptr);
    REQUIRE(drumVis->name == "Drum Visual");
    REQUIRE(drumVis->presets.size() == 4);

    for (const char* presetId : {"", "neon-beat", "cyber-grid", "gamelan-pulse", "industrial-slam"}) {
        const json settings = familySettings(*drumVis, presetId, 128.0, 1280, 720);
        const NodeGraph graph = NodeGraph::fromJson(settings["graph"]);
        REQUIRE(graph.nodes.size() == 8);
        REQUIRE(graph.cables.size() == 11);
        REQUIRE(graph.exposed.size() == 6);

        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(graph, compiled, &err));
        REQUIRE(err.empty());
        REQUIRE_FALSE(nodeGraphIsStatic(graph));
        REQUIRE(graph.nodes[0].type == "drum_sequencer");
        REQUIRE(graph.nodes[1].type == "drum_player");
    }
}

TEST_CASE("Syntetika-Studio DrumSequencer and DrumPlayer modules load 808kit WAVs and render sample-accurate audio") {
    SECTION("drum_sequencer and drum_player node types are registered with full ports and parameters") {
        const NodeTypeSpec* seqSpec = findNodeType("drum_sequencer");
        REQUIRE(seqSpec != nullptr);
        REQUIRE(seqSpec->category == NodeCategory::Midi);
        REQUIRE(seqSpec->outputs.size() == 3);

        const NodeTypeSpec* playerSpec = findNodeType("drum_player");
        REQUIRE(playerSpec != nullptr);
        REQUIRE(playerSpec->category == NodeCategory::AudioInstrument);
        REQUIRE(playerSpec->inputs.size() == 4);
        REQUIRE(playerSpec->outputs.size() == 2);
    }

    SECTION("DrumSampleBank loads 808kit WAV samples and default 16-pad categories from assets/drums") {
        auto& bank = DrumSampleBank::instance();
        const auto cats = bank.categories();
        REQUIRE_FALSE(cats.empty());
        const auto defPads = bank.defaultPadCategories();
        REQUIRE(defPads[0] == "808kit/Kick");
        REQUIRE(defPads[1] == "808kit/Clap");
        REQUIRE(defPads[2] == "808kit/HatClosed");
        REQUIRE(defPads[3] == "808kit/HatOpen");

        auto kickSample = bank.sampleInCategory("808kit/Kick", 0);
        REQUIRE(kickSample != nullptr);
        REQUIRE_FALSE(kickSample->empty());
        REQUIRE(kickSample->lengthInSamples() > 1000);
    }

    SECTION("DrumSequencerEngine supports 16 rows, velocity levels, meta-step masks, row offsets, shift, and 960 PPQ evaluation") {
        DrumSequencerEngine seq;
        REQUIRE(seq.numRows() == 8);
        REQUIRE(seq.numSteps() == 16);

        // Downbeat Kick (col 0, row 0) is active in syntetika_808 preset
        REQUIRE(seq.getCell(0, 0) == Catch::Approx(1.0f));

        // Meta-step mask toggling (8-bar loop mask)
        REQUIRE(seq.getMetaStepMask(0, 0) == 0xFFu);
        seq.toggleMetaStepBit(0, 0, 0);
        REQUIRE(seq.getMetaStepMask(0, 0) == 0xFEu);
        REQUIRE_FALSE(seq.isMetaStepActive(0, 0, 0));
        REQUIRE(seq.isMetaStepActive(1, 0, 0));
        seq.setMetaStepMask(0, 0, 0xFFu);

        // Shift right by 1 step moves col 0 Kick to col 1
        seq.clear();
        seq.setCell(0, 0, stepVelocityLevel(StepVelocityType::Accent));
        seq.shiftSteps(1);
        REQUIRE(seq.getCell(0, 0) == Catch::Approx(0.0f));
        REQUIRE(seq.getCell(1, 0) == Catch::Approx(1.0f));

        // Save and load pattern slot
        seq.savePattern(3);
        REQUIRE(seq.hasPattern(3));
        seq.clear();
        REQUIRE(seq.getCell(1, 0) == Catch::Approx(0.0f));
        REQUIRE(seq.loadPattern(3));
        REQUIRE(seq.getCell(1, 0) == Catch::Approx(1.0f));

        // Evaluate 1 bar (3840 ticks at 960 PPQ)
        seq.applyPresetPattern("syntetika_808", 1u);
        std::vector<ScheduledMidiEvent> events;
        int curStep = 0;
        float modLevel = 0.0f;
        seq.evaluateTickRange(0, 3840, 960, events, curStep, modLevel);
        REQUIRE(events.size() >= 12);
        REQUIRE(modLevel > 0.2f);
    }

    SECTION("DrumPlayerEngine renders 16-pad interpolated WAV playback with dual playhead crossfade, hat choke linkId, and stereo widener") {
        DrumPlayerEngine player;
        DrumPlayerConfig cfg;
        cfg.volume = 1.2f;
        cfg.widen = 24;
        player.configure(cfg);

        REQUIRE_FALSE(player.padSampleName(0).empty());

        // Trigger Open Hat (pad 3, link_id = 0) and render 256 samples
        player.playPad(3, 120);
        float peakOpenHat = 0.0f;
        for (int i = 0; i < 256; ++i) {
            float l = 0.0f, r = 0.0f;
            player.renderStereoSample(48000.0f, l, r);
            peakOpenHat = std::max(peakOpenHat, std::max(std::fabs(l), std::fabs(r)));
        }
        REQUIRE(peakOpenHat > 0.005f);
        REQUIRE(player.padPlayProgress(3) < 1.0f);

        // Trigger Closed Hat (pad 2, link_id = 0) -> chokes Open Hat (pad 3) smoothly over 12 ms
        player.playPad(2, 127);
        for (int i = 0; i < 800; ++i) {
            float l = 0.0f, r = 0.0f;
            player.renderStereoSample(48000.0f, l, r);
        }
        // After > 12 ms (576 samples at 48 kHz), choked Open Hat playhead has finished fading out
        REQUIRE(player.padPlayProgress(3) == Catch::Approx(1.0f));

        // Trigger Kick (pad 0) and verify strong output and envelope follower
        player.playPad(0, 127);
        float peakKick = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            float l = 0.0f, r = 0.0f;
            player.renderStereoSample(48000.0f, l, r);
            peakKick = std::max(peakKick, std::max(std::fabs(l), std::fabs(r)));
        }
        REQUIRE(peakKick > 0.05f);
        REQUIRE(player.lastEnvelope() > 0.02f);
    }
}

TEST_CASE("Syntetika-Studio Wave 1 modules (Categories 1, 2, 3) operate at 960 PPQ and 48 kHz") {
    SECTION("Category 1: EuclideanSequencer and M185Sequencer") {
        // Test Bjorklund / bucket Euclidean algorithm E(3, 8, 0) -> "10010010"
        const std::string e38 = EuclideanSequencerEngine::getEuclideanRhythm(3, 8, 0);
        REQUIRE(e38.size() == 8);
        REQUIRE(e38[0] == '1');
        int ones = 0;
        for (char c : e38) if (c == '1') ++ones;
        REQUIRE(ones == 3);

        EuclideanSequencerEngine euc;
        euc.applyInitialState(1);
        std::vector<ScheduledMidiEvent> eucEvents;
        float eucMod = 0.0f;
        euc.evaluateTickRange(0, 3840, 960, eucEvents, eucMod);
        REQUIRE(eucEvents.size() >= 16);
        REQUIRE(eucMod > 0.4f);

        M185SequencerEngine m185;
        REQUIRE(m185.totalPulses() == 16);
        std::vector<ScheduledMidiEvent> m185Events;
        int stageIdx = -1;
        float m185Mod = 0.0f;
        m185.evaluateTickRange(0, 3840, 960, m185Events, stageIdx, m185Mod);
        REQUIRE(m185Events.size() >= 8);
        REQUIRE(stageIdx >= 0);
        REQUIRE(m185Mod > 0.1f);
    }

    SECTION("Category 2: KarplusStrong, ModelDSynth (Moog Ladder), and LiveGranulator") {
        KarplusStrongEngine ks;
        ScheduledMidiEvent onEv;
        onEv.type = ScheduledMidiEvent::Type::NoteOn;
        onEv.data1 = 60;
        onEv.data2 = 120;
        ks.triggerEvent(onEv);

        float ksPeak = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            const float s = ks.renderSample(48000.0f);
            ksPeak = std::max(ksPeak, std::fabs(s));
        }
        REQUIRE(ksPeak > 0.05f);
        REQUIRE(ks.lastEnvelope() > 0.02f);

        ModelDSynthEngine modelD;
        modelD.triggerEvent(onEv);
        float mdPeak = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            const float s = modelD.renderSample(48000.0f);
            mdPeak = std::max(mdPeak, std::fabs(s));
        }
        REQUIRE(mdPeak > 0.05f);
        REQUIRE(modelD.lastEnvelope() > 0.05f);

        LiveGranulatorEngine gran;
        float granPeak = 0.0f;
        for (int i = 0; i < 4096; ++i) {
            const float inSig = std::sin(i * 0.05f) * 0.5f;
            float outL = 0.0f, outR = 0.0f;
            gran.processStereoSample(48000.0f, inSig, inSig, outL, outR);
            granPeak = std::max(granPeak, std::max(std::fabs(outL), std::fabs(outR)));
        }
        REQUIRE(granPeak > 0.05f);
    }

    SECTION("Category 3: Stutter, Freeverb, MultitapDelay, and Pumper") {
        StutterEngine stutter;
        StutterConfig stCfg;
        stCfg.engage = true;
        stutter.configure(stCfg);

        float stPeak = 0.0f;
        for (int i = 0; i < 2048; ++i) {
            const float inSig = std::sin(i * 0.08f) * 0.6f;
            float outL = 0.0f, outR = 0.0f;
            stutter.processStereoSample(48000.0f, 128.0, i / 24000.0, inSig, inSig, outL, outR);
            stPeak = std::max(stPeak, std::fabs(outL));
        }
        REQUIRE(stutter.isStuttering());
        REQUIRE(stPeak > 0.05f);

        FreeverbEngine reverb;
        float revTailPeak = 0.0f;
        for (int i = 0; i < 4096; ++i) {
            const float inSig = (i < 512) ? std::sin(i * 0.1f) * 0.8f : 0.0f;
            float outL = 0.0f, outR = 0.0f;
            reverb.processStereoSample(inSig, inSig, outL, outR);
            if (i > 2000) revTailPeak = std::max(revTailPeak, std::fabs(outL));
        }
        REQUIRE(revTailPeak > 0.0005f);

        MultitapDelayEngine delay;
        MultitapDelayConfig dCfg;
        dCfg.bpm_sync = false;
        dCfg.delay_ms = 25.0f; // 1200 samples at 48 kHz
        delay.configure(dCfg);
        float echoPeak = 0.0f;
        for (int i = 0; i < 3000; ++i) {
            const float inSig = (i < 200) ? 0.8f : 0.0f;
            float outL = 0.0f, outR = 0.0f;
            delay.processStereoSample(48000.0f, 120.0, inSig, inSig, outL, outR);
            if (i >= 1200 && i <= 1500) echoPeak = std::max(echoPeak, std::max(std::fabs(outL), std::fabs(outR)));
        }
        REQUIRE(echoPeak > 0.05f);

        PumperEngine pumper;
        REQUIRE(pumper.evaluateAtBeat(0.05) < 0.5f); // Ducked near start of beat
        REQUIRE(pumper.evaluateAtBeat(0.85) > 0.9f); // Recovered near end of beat
    }
}

TEST_CASE("Infinite deduplicated upgrade: 10-genre A/B/C DrumSequencer grooves + Metallic, Wavetable, TransientShaper, AudioAnalyze, and 4 Visual nodes") {
    SECTION("DrumSequencer supports all 10 Infinite genre categories across Part A, Part B, and Part C") {
        static constexpr const char* kGenres[10] = {
            "rock_pop", "funk_breaks", "hip_hop", "electronic", "latin_caribbean",
            "brazil", "mena_arabic", "india_tabla", "africa_world", "jazz_swing"};
        static constexpr const char* kParts[3] = {"part_a", "part_b", "part_c"};

        for (const char* genre : kGenres) {
            for (const char* part : kParts) {
                DrumSequencerEngine seq;
                DrumSequencerConfig cfg;
                cfg.pattern_style = genre;
                cfg.groove_part = part;
                seq.configure(cfg);

                std::vector<ScheduledMidiEvent> events;
                int curStep = 0;
                float modOut = 0.0f;
                seq.evaluateTickRange(0, 3840, 960, events, curStep, modOut);
                REQUIRE_FALSE(events.empty());
                REQUIRE(modOut > 0.2f);
            }
        }
    }

    SECTION("MetallicResonator, WavetableSynth, TransientShaper, and AudioAnalyze operate cleanly at 48 kHz") {
        ScheduledMidiEvent onEv;
        onEv.type = ScheduledMidiEvent::Type::NoteOn;
        onEv.data1 = 62;
        onEv.data2 = 120;

        MetallicResonatorEngine metallic;
        metallic.triggerEvent(onEv);
        float metPeak = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            metPeak = std::max(metPeak, std::fabs(metallic.renderSample(48000.0f)));
        }
        REQUIRE(metPeak > 0.05f);
        REQUIRE(metallic.lastEnvelope() > 0.02f);

        WavetableSynthEngine wt;
        wt.triggerEvent(onEv);
        float wtPeak = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            wtPeak = std::max(wtPeak, std::fabs(wt.renderSample(48000.0f)));
        }
        REQUIRE(wtPeak > 0.05f);
        REQUIRE(wt.lastEnvelope() > 0.05f);

        TransientShaperEngine ts;
        AudioAnalyzeEngine analyze;
        float tsPeak = 0.0f;
        float onsetPeak = 0.0f;
        for (int i = 0; i < 1024; ++i) {
            // Sharp drum transient burst in first 128 samples
            const float inSig = (i < 128) ? std::sin(i * 0.25f) * 0.85f : 0.0f;
            float outL = 0.0f, outR = 0.0f;
            ts.processStereoSample(48000.0f, inSig, inSig, outL, outR);
            tsPeak = std::max(tsPeak, std::fabs(outL));
            onsetPeak = std::max(onsetPeak, analyze.processSample(48000.0f, outL, outR));
        }
        REQUIRE(tsPeak > 0.5f);
        REQUIRE(ts.lastTransientEnv() > 0.1f);
        REQUIRE(onsetPeak > 0.1f);
    }

    SECTION("All 12 unique Infinite visual nodes are registered and compile in multi-stage graphs") {
        static constexpr const char* kVisTypes[12] = {
            "audio_ribbon",   "reaction_diffusion", "voronoi",       "fx_glitch",
            "trails",         "kaleidoscope",       "audio_displace","parametric_3d",
            "lsystem",        "metaballs",          "color_map",     "switcher"};
        for (const char* vType : kVisTypes) {
            const NodeTypeSpec* spec = findNodeType(vType);
            REQUIRE(spec != nullptr);
            REQUIRE(spec->domain == NodeDomain::Visual);
            REQUIRE((spec->category == NodeCategory::VisualSource ||
                     spec->category == NodeCategory::VisualEffect));
        }

        // Build a complete graph chaining Parametric 3D + LSystem + Metaballs -> Switcher -> Kaleidoscope -> Trails -> ColorMap -> Output
        NodeGraph graph;
        auto addN = [&](uint32_t id, const char* type) {
            NodeGraphNode n;
            n.id = id;
            n.type = type;
            if (const NodeTypeSpec* s = findNodeType(type)) n.params = defaultParams(*s);
            graph.nodes.push_back(n);
        };
        addN(1, "parametric_3d");
        addN(2, "lsystem");
        addN(3, "metaballs");
        addN(4, "audio_ribbon");
        addN(5, "switcher");
        addN(6, "kaleidoscope");
        addN(7, "trails");
        addN(8, "color_map");
        addN(9, "audio_displace");
        addN(10, "output");

        graph.cables = {
            NodeGraphCable{1, "out", 5, "in1"},
            NodeGraphCable{2, "out", 5, "in2"},
            NodeGraphCable{3, "out", 5, "in3"},
            NodeGraphCable{4, "out", 5, "in4"},
            NodeGraphCable{5, "out", 6, "in"},
            NodeGraphCable{6, "out", 7, "in"},
            NodeGraphCable{7, "out", 8, "in"},
            NodeGraphCable{8, "out", 9, "in"},
            NodeGraphCable{9, "out", 10, "in"},
        };

        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(graph, compiled, &err));
        REQUIRE(err.empty());
        REQUIRE_FALSE(nodeGraphIsStatic(graph));
    }
}

TEST_CASE("MIDI FX chain (BouncingBalls -> Chorder -> Arpeggiator -> NoteEcho) and new Audiovisual Source Families") {
    SECTION("BouncingBalls, Chorder, Arpeggiator, and NoteEcho process 960 PPQ MIDI streams end-to-end") {
        BouncingBallsEngine balls;
        std::vector<ScheduledMidiEvent> ballEvents;
        float ballMod = 0.0f;
        // Evaluate 2 bars (7680 ticks) so balls drop and bounce multiple times
        balls.evaluateTickRange(0, 7680, 960, ballEvents, ballMod);
        REQUIRE(ballEvents.size() >= 6);
        REQUIRE(ballMod > 0.1f);

        // Grid/cycle alignment: starting mid-cycle must pre-roll to the same deterministic
        // phase as evaluating continuously from cycle start, and every physics step/event
        // must land on the fixed 16-tick beat-grid lattice (no block-boundary drift).
        BouncingBallsEngine blocks;
        std::vector<ScheduledMidiEvent> blockEvents;
        float blockMod = 0.0f;
        for (uint64_t t = 0; t < 3840; t += 47) {
            std::vector<ScheduledMidiEvent> chunk;
            blocks.evaluateTickRange(t, std::min<uint64_t>(3840, t + 47), 960, chunk,
                                     blockMod);
            blockEvents.insert(blockEvents.end(), chunk.begin(), chunk.end());
        }
        for (const ScheduledMidiEvent& ev : blockEvents) {
            REQUIRE((ev.execute_tick % 16u) == 0u);
        }
        BouncingBallsEngine midCycle;
        std::vector<ScheduledMidiEvent> midEvents;
        float midMod = 0.0f;
        midCycle.evaluateTickRange(1234, 3840, 960, midEvents, midMod);
        // Ignore NoteOffs that release notes started before the mid-cycle trigger; a freshly
        // triggered clip begins with deterministic ball state, not stale releases.
        std::vector<ScheduledMidiEvent> expected;
        for (const ScheduledMidiEvent& ev : blockEvents) {
            if (ev.type == ScheduledMidiEvent::Type::NoteOff &&
                ev.execute_tick < 1248u + 240u)
                continue;
            if (ev.execute_tick >= 1248) expected.push_back(ev);
        }
        REQUIRE_FALSE(expected.empty());
        auto eventOrder = [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
            return std::tie(a.execute_tick, a.type, a.data1, a.data2) <
                   std::tie(b.execute_tick, b.type, b.data1, b.data2);
        };
        std::sort(expected.begin(), expected.end(), eventOrder);
        std::sort(midEvents.begin(), midEvents.end(), eventOrder);
        REQUIRE(midEvents.size() == expected.size());
        for (size_t i = 0; i < expected.size(); ++i) {
            REQUIRE(midEvents[i].execute_tick == expected[i].execute_tick);
            REQUIRE(midEvents[i].type == expected[i].type);
            REQUIRE(midEvents[i].data1 == expected[i].data1);
            REQUIRE(midEvents[i].data2 == expected[i].data2);
        }

        // Chorder expands a single NoteOn into 3+ chord tones
        ChorderEngine chorder;
        ChorderConfig cCfg;
        cCfg.chord_type = ChordType::Seventh;
        chorder.configure(cCfg);
        ScheduledMidiEvent singleOn;
        singleOn.execute_tick = 0;
        singleOn.type = ScheduledMidiEvent::Type::NoteOn;
        singleOn.data1 = 60;
        singleOn.data2 = 100;
        std::vector<ScheduledMidiEvent> chordEvents;
        chorder.processBlock(0, 480, {singleOn}, chordEvents);
        REQUIRE(chordEvents.size() == 4);

        // Arpeggiator steps across the chord notes over 1 bar (3840 ticks)
        ArpeggiatorEngine arp;
        std::vector<ScheduledMidiEvent> arpEvents;
        float arpMod = 0.0f;
        arp.processBlock(0, 3840, 960, chordEvents, arpEvents, arpMod);
        REQUIRE(arpEvents.size() >= 8);
        REQUIRE(arpMod > 0.1f);

        // NoteEcho adds echo repeats and ratchets
        NoteEchoEngine echo;
        NoteEchoConfig eCfg;
        eCfg.echoes = 3;
        eCfg.ratchet = 2;
        echo.configure(eCfg);
        std::vector<ScheduledMidiEvent> echoEvents;
        echo.processBlock(0, 3840, 960, {singleOn}, echoEvents);
        REQUIRE(echoEvents.size() >= 5);
    }

    SECTION("All new Visual and Audio Visual (Beat/Drum, Bassline, Melody) Source Families compile valid patches") {
        static constexpr const char* kNewFamilies[] = {
            "parametric_3d",   "voronoi_plexus",   "metaballs",       "reaction_diffusion",
            "lsystem_fractal", "euclidean_drums",  "acid_tunnel",     "wavetable_bass",
            "euclidean_gamelan", "physics_plucks", "arp_superformula"};
        for (const char* famId : kNewFamilies) {
            const SourceFamily* fam = findSourceFamily(famId);
            REQUIRE(fam != nullptr);
            REQUIRE_FALSE(fam->presets.empty());
            for (const SourceFamilyPreset& p : fam->presets) {
                const json settings = familySettings(*fam, p.id, 128.0, 1280, 720);
                const NodeGraph g = NodeGraph::fromJson(settings["graph"]);
                REQUIRE(g.nodes.size() >= 2);
                CompiledGraph compiled;
                std::string err;
                REQUIRE(compileNodeGraph(g, compiled, &err));
                REQUIRE(err.empty());
                REQUIRE_FALSE(nodeGraphIsStatic(g));
            }
        }

        // Acid Tunnel keeps its echo repeats on the master beat grid (no humanize jitter).
        {
            const SourceFamily* acid = findSourceFamily("acid_tunnel");
            const NodeGraph acidGraph = NodeGraph::fromJson(
                familySettings(*acid, "berlin-303", 120.0, 1280, 720)["graph"]);
            const NodeGraphNode* echoNode = acidGraph.findNode(2);
            REQUIRE(echoNode != nullptr);
            REQUIRE(echoNode->type == "note_echo");
            REQUIRE(echoNode->params.value("humanize", 1.0f) == 0.0f);
        }

        // Wavetable Bass keeps its generated notes on the exact 16th grid (no random micro
        // timing offsets) so the sequencer stays locked to the master transport.
        {
            const SourceFamily* wt = findSourceFamily("wavetable_bass");
            const NodeGraph wtGraph = NodeGraph::fromJson(
                familySettings(*wt, wt->presets[0].id, 120.0, 1280, 720)["graph"]);
            const NodeGraphNode* seqNode = wtGraph.findNode(1);
            REQUIRE(seqNode != nullptr);
            REQUIRE(seqNode->type == "sequencer");
            REQUIRE(seqNode->params.value("micro_timing", 1.0f) == 0.0f);
        }

        // Verify Audio Visual sub-groups: Beat / Drum ("av_drum"), Bassline ("av_bassline"), Melody ("av_melody")
        REQUIRE(findSourceFamily("drum_visual")->section == "av_drum");
        REQUIRE(findSourceFamily("euclidean_drums")->section == "av_drum");
        REQUIRE(findSourceFamily("acid_tunnel")->section == "av_bassline");
        REQUIRE(findSourceFamily("wavetable_bass")->section == "av_bassline");
        REQUIRE(findSourceFamily("euclidean_gamelan")->section == "av_melody");
        REQUIRE(findSourceFamily("physics_plucks")->section == "av_melody");
        REQUIRE(findSourceFamily("arp_superformula")->section == "av_melody");
        REQUIRE(findSourceFamily("parametric_3d")->section == "video");

        // Regression check: Drum Visual default ("syntetika_808", seed=1) must populate active drum steps
        const SourceFamily* drumVis = findSourceFamily("drum_visual");
        const json dvSettings = familySettings(*drumVis, "neon-beat", 128.0, 1280, 720);
        const NodeGraph dvGraph = NodeGraph::fromJson(dvSettings["graph"]);
        const NodeGraphNode& seqNode = dvGraph.nodes[0];
        DrumSequencerEngine dseq;
        dseq.configure(drumSequencerConfigFromJson(seqNode.params, seqNode.data));
        REQUIRE(dseq.getCell(0, 0) > 0.5f);
        std::vector<ScheduledMidiEvent> dvEvents;
        int curStep = 0;
        float modOut = 0.0f;
        dseq.evaluateTickRange(0, 3840, 960, dvEvents, curStep, modOut);
        REQUIRE(dvEvents.size() >= 12);
    }

    SECTION("Real-time 48 kHz multi-engine audiovisual DSP throughput budget") {
        ModelDSynthEngine modelD;
        ModelDSynthConfig mdCfg;
        mdCfg.cutoff = 1400.0f;
        mdCfg.resonance = 0.65f;
        modelD.configure(mdCfg);

        WavetableSynthEngine wt;
        WavetableSynthConfig wtCfg;
        wtCfg.table = WavetableBankKind::DigitalGrit;
        wtCfg.unison = 4;
        wt.configure(wtCfg);

        TransientShaperEngine ts;
        ts.configure(TransientShaperConfig{});

        ScheduledMidiEvent note1;
        note1.type = ScheduledMidiEvent::Type::NoteOn;
        note1.data1 = 36;
        note1.data2 = 115;
        modelD.triggerEvent(note1);

        ScheduledMidiEvent note2 = note1;
        note2.data1 = 60;
        wt.triggerEvent(note2);
        note2.data1 = 64;
        wt.triggerEvent(note2);

        const auto t0 = std::chrono::steady_clock::now();
        float peak = 0.0f;
        constexpr int kFrames = 48000; // 1.0 full second of 48 kHz stereo synthesis
        for (int i = 0; i < kFrames; ++i) {
            const float s = modelD.renderSample(48000.0f, 0.15f, 0.0f, 0.0f) +
                            wt.renderSample(48000.0f, 0.2f, 0.1f, 0.1f);
            float outL = 0.0f, outR = 0.0f;
            ts.processStereoSample(48000.0f, s, s, outL, outR);
            peak = std::max(peak, std::fabs(outL));
        }
        const double elapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        REQUIRE(peak > 0.05f);
        // 1,000 ms of simultaneous polyphonic Model-D + 4x-unison Wavetable + Transient Shaper
        // must synthesize well under real-time budget (< 250 ms even on slow CI runners).
        REQUIRE(elapsedMs < 250.0);
    }
}

TEST_CASE("Synth Macro bindings and per-clip envelopes serialize, interpolate and duplicate") {
    // Every built-in instrument kind exposed in the MIDI Clip panel has a 5-macro table.
    const MidiMacroBindingTable* poly = midiMacroBindings("poly_synth");
    REQUIRE(poly != nullptr);
    REQUIRE(std::string((*poly)[0].key) == "cutoff");
    REQUIRE(std::string((*poly)[0].label) == "Cutoff");
    REQUIRE(midiMacroSlotIndex("poly_synth", "cutoff") == 0);
    REQUIRE(midiMacroSlotIndex("poly_synth", "drive") == 4);
    REQUIRE(midiMacroSlotIndex("poly_synth", "missing") == -1);
    REQUIRE(midiMacroBindings("vst") == nullptr);
    REQUIRE(midiMacroBindings("node") == nullptr);
    REQUIRE(midiMacroBindings("none") == nullptr);
    for (const char* kind : {"poly_synth", "model_d", "wavetable", "drum_player",
                             "drum_synth", "karplus_strong", "metallic"}) {
        const MidiMacroBindingTable* table = midiMacroBindings(kind);
        REQUIRE(table != nullptr);
        for (const MidiMacroBinding& b : *table) {
            REQUIRE(b.key != nullptr);
            REQUIRE(*b.key != '\0');
            REQUIRE(b.maxVal > b.minVal);
            const float minNorm = midiMacroRealToNorm(b, b.minVal);
            const float maxNorm = midiMacroRealToNorm(b, b.maxVal);
            REQUIRE(minNorm == Catch::Approx(0.0f).margin(1e-4f));
            REQUIRE(maxNorm == Catch::Approx(1.0f).margin(1e-4f));
            REQUIRE(midiMacroNormToReal(b, minNorm) == Catch::Approx(b.minVal).margin(1e-3f));
            REQUIRE(midiMacroNormToReal(b, maxNorm) == Catch::Approx(b.maxVal).margin(1e-3f));
        }
    }
    // Logarithmic cutoff range and integer macro rounding.
    REQUIRE(midiMacroNormToReal((*poly)[0], 0.0f) == Catch::Approx(80.0f));
    REQUIRE(midiMacroNormToReal((*poly)[0], 1.0f) == Catch::Approx(12000.0f));
    REQUIRE(midiMacroRealToNorm((*poly)[0], 2200.0f) ==
            Catch::Approx(std::log(2200.0f / 80.0f) / std::log(12000.0f / 80.0f)));
    const MidiMacroBindingTable* drums = midiMacroBindings("drum_player");
    REQUIRE(drums != nullptr);
    REQUIRE(midiMacroNormToReal((*drums)[1], 0.3333f) ==
            Catch::Approx(std::round(-150.0f + 300.0f * 0.3333f)));
    REQUIRE(std::fabs(midiMacroNormToReal((*drums)[1], 0.3333f) -
                      std::round(midiMacroNormToReal((*drums)[1], 0.3333f))) < 1e-4f);

    // Envelope keyframes are normalized to sorted, clamped, duplicate-free curves.
    MidiClipData clip;
    clip.length_beats = 4.0f;
    clip.notes = {{60, 0.0, 0.5f, 0.9f, 1.0f}};
    MidiMacroEnvelope& cutoffEnv = ensureMidiMacroEnvelope(clip, "cutoff");
    cutoffEnv.keyframes = {{4.0, 2.0f}, {0.0, -1.0f}, {2.0f, 0.2f}, {2.0, 0.8f}};
    normalizeMidiClipMacroEnvelopes(clip);
    REQUIRE(clip.synth_macro_envelopes.size() == 1);
    const MidiMacroEnvelope* normalized = findMidiMacroEnvelope(clip, "cutoff");
    REQUIRE(normalized != nullptr);
    REQUIRE(normalized->keyframes.size() == 3);
    REQUIRE(normalized->keyframes[0].beat == Catch::Approx(0.0));
    REQUIRE(normalized->keyframes[0].value == Catch::Approx(0.0f));
    REQUIRE(normalized->keyframes[1].beat == Catch::Approx(2.0));
    REQUIRE(normalized->keyframes[1].value == Catch::Approx(0.8f)); // last duplicate wins
    REQUIRE(normalized->keyframes[2].beat == Catch::Approx(4.0));
    REQUIRE(normalized->keyframes[2].value == Catch::Approx(1.0f));

    // Piecewise-linear interpolation with held endpoints.
    REQUIRE(midiMacroEnvelopeValue(*normalized, -1.0) == Catch::Approx(0.0f));
    REQUIRE(midiMacroEnvelopeValue(*normalized, 0.0) == Catch::Approx(0.0f));
    REQUIRE(midiMacroEnvelopeValue(*normalized, 1.0) == Catch::Approx(0.4f));
    REQUIRE(midiMacroEnvelopeValue(*normalized, 2.0) == Catch::Approx(0.8f));
    REQUIRE(midiMacroEnvelopeValue(*normalized, 3.0) == Catch::Approx(0.9f));
    REQUIRE(midiMacroEnvelopeValue(*normalized, 9.0) == Catch::Approx(1.0f));
    MidiMacroEnvelope emptyEnv;
    REQUIRE(midiMacroEnvelopeValue(emptyEnv, 1.0) == Catch::Approx(0.5f));

    // MIDI clip JSON round-trip keeps the envelopes; legacy clips stay schema-identical.
    const json encodedClip = clip;
    REQUIRE(encodedClip.contains("synth_macro_envelopes"));
    const MidiClipData decodedClip = encodedClip.get<MidiClipData>();
    REQUIRE(decodedClip == clip);
    REQUIRE(decodedClip.synth_macro_envelopes.size() == 1);
    REQUIRE(findMidiMacroEnvelope(decodedClip, "cutoff")->keyframes.size() == 3);
    MidiClipData legacy;
    legacy.notes = {{64, 1.0, 0.25, 0.8f, 1.0f}};
    const json legacyJson = legacy;
    REQUIRE_FALSE(legacyJson.contains("synth_macro_envelopes"));

    // Full Clip serialization carries per-clip envelopes too.
    Clip fullClip;
    fullClip.id = 501;
    fullClip.source = makePureMidiClipSource();
    fullClip.midi_clip = clip;
    const json fullClipJson = fullClip;
    const Clip decodedFullClip = fullClipJson.get<Clip>();
    REQUIRE(decodedFullClip.midi_clip == clip);

    // x2 Duplicate Loop mirrors keyframes into the second pass, preserving the first pass.
    MidiClipData loop;
    loop.length_beats = 4.0f;
    loop.notes = {{60, 0.0, 0.5f, 0.9f, 1.0f}};
    MidiMacroEnvelope& loopEnv = ensureMidiMacroEnvelope(loop, "cutoff");
    loopEnv.keyframes = {{0.0, 0.1f}, {2.0, 0.7f}};
    const MidiClipData doubled = duplicateMidiClipLoop(loop, 64.0f);
    REQUIRE(doubled.length_beats == Catch::Approx(8.0f));
    const MidiMacroEnvelope* doubledEnv = findMidiMacroEnvelope(doubled, "cutoff");
    REQUIRE(doubledEnv != nullptr);
    REQUIRE(doubledEnv->keyframes.size() == 4);
    REQUIRE(doubledEnv->keyframes[0].beat == Catch::Approx(0.0));
    REQUIRE(doubledEnv->keyframes[1].beat == Catch::Approx(2.0));
    REQUIRE(doubledEnv->keyframes[2].beat == Catch::Approx(4.0));
    REQUIRE(doubledEnv->keyframes[3].beat == Catch::Approx(6.0));
    REQUIRE(doubledEnv->keyframes[2].value == Catch::Approx(0.1f));
    REQUIRE(doubledEnv->keyframes[3].value == Catch::Approx(0.7f));
}

TEST_CASE("DAW MIDI Clip Panel model, Layer Track Instrument/VST, Nota Generators & Node MIDI In") {
    SECTION("Layer Track Instrument + VST state and multi-clip MidiClipData round-trip JSON") {
        Composition comp = Composition::create_default();
        REQUIRE(comp.layers.size() >= 2);

        Layer& track = comp.layers[1];
        track.name = "Bass VST Track";
        track.instrument.kind = "vst";
        track.instrument.plugin_path = "C:/Program Files/Common Files/VST3/Vital.vst3";
        track.instrument.plugin_name = "Vital";
        track.instrument.state_b64 = "VklUQUxfU1RBVEVfQ0hVTks=";
        track.instrument.gain = 0.92f;

        LayerAudioFxSpec fx;
        fx.kind = "reverb";
        fx.mix = 0.45f;
        track.audio_effects = {fx};

        // Two distinct MIDI Clips on the same Layer sharing 1 Layer Instrument
        Clip clipA;
        clipA.id = 101;
        clipA.name = "Intro Bass";
        clipA.source = makePureMidiClipSource();
        clipA.midi_clip.length_beats = 4.0f;
        clipA.midi_clip.scale_root = 2; // D
        clipA.midi_clip.scale_mode = 1; // Natural Minor
        clipA.midi_clip.notes = {{38, 0.0, 0.5, 0.95f, 1.0f}, {45, 1.0, 0.5, 0.80f, 1.0f}};

        Clip clipB;
        clipB.id = 102;
        clipB.name = "Drop Bass";
        clipB.source = makePureMidiClipSource();
        clipB.midi_clip.length_beats = 8.0f;
        clipB.midi_clip.notes = {{38, 0.0, 0.25, 1.0f, 1.0f}, {50, 0.5, 0.25, 0.88f, 1.0f}};

        track.clips[0] = clipA;
        track.clips[1] = clipB;

        const json encoded = comp;
        const Composition decoded = encoded.get<Composition>();

        REQUIRE(decoded.layers[1].instrument == track.instrument);
        REQUIRE(decoded.layers[1].audio_effects == track.audio_effects);
        REQUIRE(decoded.layers[1].clips[0].has_value());
        REQUIRE(decoded.layers[1].clips[1].has_value());
        REQUIRE(isPureMidiClipSource(decoded.layers[1].clips[0]->source));
        REQUIRE(decoded.layers[1].clips[0]->midi_clip == clipA.midi_clip);
        REQUIRE(decoded.layers[1].clips[1]->midi_clip == clipB.midi_clip);
    }

    SECTION("Node Instrument graph + parallel External MIDI Out round-trip/legacy migration") {
        NodeGraph instrument = createNodeInstrumentGraph();
        REQUIRE(instrument.nodes.size() == 3);
        REQUIRE(instrument.nodes[0].type == "midi_layer");
        REQUIRE(instrument.nodes[1].type == "synth");
        REQUIRE(instrument.nodes[2].type == "audio_output");
        REQUIRE(instrument.cables.size() == 2);
        CompiledGraph compiled;
        REQUIRE(compileNodeGraph(instrument, compiled));
        REQUIRE_FALSE(nodeGraphIsStatic(instrument));
        REQUIRE_FALSE(ensureMidiLayerNode(instrument));

        NodeGraph upgraded = NodeGraph::createDefault();
        REQUIRE(ensureMidiLayerNode(upgraded));
        int midiLayerNodes = 0;
        for (const NodeGraphNode& node : upgraded.nodes)
            if (node.type == "midi_layer") ++midiLayerNodes;
        REQUIRE(midiLayerNodes == 1);
        REQUIRE(compileNodeGraph(upgraded, compiled));
        REQUIRE_FALSE(ensureMidiLayerNode(upgraded));

        LayerInstrumentSpec parallel;
        parallel.kind = "vst";
        parallel.plugin_path = "C:/Program Files/Common Files/VST3/Test.vst3";
        parallel.midi_channel = 2;
        parallel.midi_out_enabled = true;
        parallel.midi_out_device = "LoopBe Internal MIDI";
        parallel.midi_out_channel = 5;
        parallel.midi_out_offset_ms = 24.0f;
        const json encoded = parallel;
        const auto back = encoded.get<LayerInstrumentSpec>();
        REQUIRE(back == parallel);
        REQUIRE(back.midi_out_enabled);
        REQUIRE(back.midi_out_device == "LoopBe Internal MIDI");
        REQUIRE(back.midi_out_channel == 5);
        REQUIRE(back.midi_out_offset_ms == Catch::Approx(24.0f));

        LayerInstrumentSpec nodeInstrument;
        nodeInstrument.kind = "node";
        const auto nodeBack = json(nodeInstrument).get<LayerInstrumentSpec>();
        REQUIRE(nodeBack.kind == "node");
        REQUIRE_FALSE(nodeBack.midi_out_enabled);

        const json legacy = json{{"kind", "midi_out"},
                                 {"plugin_path", "LoopBe1"},
                                 {"plugin_name", "MIDI Out: LoopBe1"},
                                 {"midi_channel", 10}};
        const auto migrated = legacy.get<LayerInstrumentSpec>();
        REQUIRE(migrated.kind == "none");
        REQUIRE(migrated.midi_out_enabled);
        REQUIRE(migrated.midi_out_device == "LoopBe1");
        REQUIRE(migrated.midi_out_channel == 10);
        REQUIRE(migrated.midi_out_offset_ms == Catch::Approx(0.0f));
        REQUIRE(migrated.midi_channel == 0);
        REQUIRE(migrated.plugin_path.empty());

        const json legacyAuto = json{{"kind", "midi_out"}, {"midi_channel", 0}};
        const auto migratedAuto = legacyAuto.get<LayerInstrumentSpec>();
        REQUIRE(migratedAuto.kind == "none");
        REQUIRE(migratedAuto.midi_out_enabled);
        REQUIRE(migratedAuto.midi_out_channel == 0);
    }

    SECTION("Nota-style Random MIDI Part & Drum Generators are deterministic, in-scale, and de-overlapped") {
        REQUIRE(midiPartGenres().size() == 24);
        bool hasArabic = false, hasBali = false, hasPsyJazz = false;
        for (const MidiGenreInfo& genre : midiPartGenres()) {
            if (std::string(genre.id) == "arabic" && std::string(genre.name) == "Arabic")
                hasArabic = true;
            if (std::string(genre.id) == "bali" && std::string(genre.name) == "Bali")
                hasBali = true;
            if (std::string(genre.id) == "psychedelic-jazz-fusion" &&
                std::string(genre.name) == "Psychedelic Jazz Fusion")
                hasPsyJazz = true;
        }
        REQUIRE(hasArabic);
        REQUIRE(hasBali);
        REQUIRE(hasPsyJazz);

        MidiPartGenOptions bassOpts;
        bassOpts.part = MidiPartKind::Bassline;
        bassOpts.genre_a = "house";
        bassOpts.genre_b = "jazz";
        bassOpts.mix = 0.35;
        bassOpts.root = 0;        // C
        bassOpts.scale_index = 1; // Natural Minor
        bassOpts.density = 0.65;
        bassOpts.variation = 0.40;

        const auto bass1 = generateMidiPart(16.0, 4, bassOpts, 777);
        const auto bass2 = generateMidiPart(16.0, 4, bassOpts, 777);
        const auto bassDiff = generateMidiPart(16.0, 4, bassOpts, 778);
        REQUIRE_FALSE(bass1.empty());
        REQUIRE(bass1 == bass2);       // Pure deterministic seed!
        REQUIRE(bass1 != bassDiff);    // Reroll produces new take!
        for (const auto& n : bass1) {
            REQUIRE(n.pitch >= 21);
            REQUIRE(n.pitch <= 55);
            REQUIRE(n.start >= 0.0);
            REQUIRE(n.start + n.length <= 16.0 + 1e-6);
            REQUIRE(isPitchInMidiClipScale(n.pitch, 0, 1));
        }

        // Pad generator produces polyphonic voice-led chords
        MidiPartGenOptions padOpts = bassOpts;
        padOpts.part = MidiPartKind::Pad;
        const auto padNotes = generateMidiPart(16.0, 4, padOpts, 42);
        REQUIRE(padNotes.size() >= 12);

        // Melody generator produces motif with >= 3 distinct pitches
        MidiPartGenOptions melOpts = bassOpts;
        melOpts.part = MidiPartKind::Melody;
        const auto melNotes = generateMidiPart(16.0, 4, melOpts, 42);
        REQUIRE(melNotes.size() >= 8);

        // Drum generator maps roles and prevents OpenHat + ClosedHat collisions on same step
        DrumPatternGenOptions drumOpts;
        drumOpts.genre_a = "house";
        drumOpts.genre_b = "breakbeat";
        drumOpts.alternate_bars = true;
        drumOpts.density = 0.7;
        drumOpts.variation = 0.5;
        const auto voices = defaultDrumPadVoices(true); // 0..15 pads
        const auto drumNotes = generateDrumPattern(voices, 16.0, 4, drumOpts, 1234);
        REQUIRE(drumNotes.size() >= 16);

        // ClosedHat = pad 2, OpenHat = pad 3: never hit on exact same 16th step
        std::set<int> openSteps;
        for (const auto& n : drumNotes) {
            if (n.pitch == 3) openSteps.insert(static_cast<int>(std::lround(n.start * 4.0)));
        }
        for (const auto& n : drumNotes) {
            if (n.pitch == 2) {
                const int st = static_cast<int>(std::lround(n.start * 4.0));
                REQUIRE(openSteps.count(st) == 0);
            }
        }

        // Arabic and Bali are dense genres: busier than House on both drums and melodic
        // parts at identical settings, and stay deterministic/in-scale.
        auto denseCount = [&](const char* genre, MidiPartKind kind) {
            MidiPartGenOptions o;
            o.part = kind;
            o.genre_a = genre;
            o.root = 2;
            o.scale_index = (std::string(genre) == "bali") ? 8 : 3;
            o.density = 0.6;
            o.variation = 0.0;
            return generateMidiPart(16.0, 4, o, 4242).size();
        };
        auto denseDrums = [&](const char* genre) {
            DrumPatternGenOptions o;
            o.genre_a = genre;
            o.density = 0.6;
            o.variation = 0.0;
            return generateDrumPattern(voices, 16.0, 4, o, 4242).size();
        };
        const size_t houseDrums = denseDrums("house");
        const size_t arabicDrums = denseDrums("arabic");
        const size_t baliDrums = denseDrums("bali");
        CHECK(arabicDrums > houseDrums);
        CHECK(baliDrums > houseDrums);
        CHECK(arabicDrums >= 120);
        CHECK(baliDrums >= 120);
        const size_t houseBass = denseCount("house", MidiPartKind::Bassline);
        const size_t arabicBass = denseCount("arabic", MidiPartKind::Bassline);
        const size_t baliBass = denseCount("bali", MidiPartKind::Bassline);
        CHECK(arabicBass > houseBass);
        CHECK(baliBass > houseBass);
        const size_t houseMelody = denseCount("house", MidiPartKind::Melody);
        CHECK(denseCount("arabic", MidiPartKind::Melody) > houseMelody);
        CHECK(denseCount("bali", MidiPartKind::Melody) > houseMelody);
        CHECK(denseCount("arabic", MidiPartKind::Pad) > 0);
        CHECK(denseCount("bali", MidiPartKind::Pad) > 0);

        // Psychedelic Jazz Fusion: dense hypnotic groove + five-voice pad layer, and it
        // stays in key with Persian dastgah / Indian raga scales.
        CHECK(denseDrums("psychedelic-jazz-fusion") > houseDrums);
        CHECK(denseCount("psychedelic-jazz-fusion", MidiPartKind::Bassline) > houseBass);
        CHECK(denseCount("psychedelic-jazz-fusion", MidiPartKind::Melody) > houseMelody);
        CHECK(denseCount("psychedelic-jazz-fusion", MidiPartKind::Pad) >= 24);
        for (int scaleIndex : {14, 15, 16, 17, 18, 19, 20, 21, 22}) {
            MidiPartGenOptions o;
            o.part = MidiPartKind::Melody;
            o.genre_a = "psychedelic-jazz-fusion";
            o.root = 2;
            o.scale_index = scaleIndex;
            o.density = 0.6;
            o.variation = 0.2;
            const auto notes = generateMidiPart(8.0, 4, o, 777);
            REQUIRE(!notes.empty());
            for (const MidiClipNote& n : notes)
                REQUIRE(isPitchInMidiClipScale(n.pitch, o.root, scaleIndex));
        }
    }

    SECTION("Nota-style Piano Roll Tools (Seed, Stacks, Recombine, Ornament, Connect) respect selection scope") {
        std::vector<MidiClipNote> motif = {
            {60, 0.0, 0.5, 0.9f, 1.0f},
            {63, 0.5, 0.5, 0.8f, 1.0f},
            {67, 1.5, 0.5, 0.85f, 1.0f},
            {65, 2.5, 0.5, 0.75f, 1.0f},
        };
        MidiClipToolContext ctx;
        ctx.length_beats = 8.0;
        ctx.scale_on = true;
        ctx.scale_root = 0;
        ctx.scale_index = 1; // C Minor
        ctx.seed = 99;

        MidiClipToolParams p;
        p.amount = 0.7;
        p.secondary = 0.4;
        p.steps = 2;

        // Seed grows the 4-note motif across the full 8-beat clip while staying in C Minor
        const auto grown = applyMidiClipTool(MidiClipToolId::GenSeed, motif, {}, p, ctx);
        REQUIRE(grown.size() > motif.size());
        for (const auto& n : grown) REQUIRE(isPitchInMidiClipScale(n.pitch, 0, 1));

        // Selection-scoped Stacks: only selected note index 0 grows into a chord; notes 1..3 stay untouched!
        const auto stacked = applyMidiClipTool(MidiClipToolId::GenStacks, motif, {0}, p, ctx);
        REQUIRE(stacked.size() == motif.size() + 2);

        // Ornament Roll/Ratchet subdivides notes cleanly
        p.mode = 5; // Roll
        p.rate = 0.125;
        p.amount = 1.0;
        const auto rolled = applyMidiClipTool(MidiClipToolId::TxOrnament, motif, {0}, p, ctx);
        REQUIRE(rolled.size() >= motif.size() + 3);

        // Recombine Mirror Pitch preserves note count & timing
        p.mode = 5; // Mirror Pitch
        const auto mirrored = applyMidiClipTool(MidiClipToolId::TxRecombine, motif, {}, p, ctx);
        REQUIRE(mirrored.size() == motif.size());
    }

    SECTION("MIDI In (midi_in) node compiles into MIDI FX -> Synth -> Visual modulation graph") {
        auto makeNode = [](uint32_t id, const char* type, float x, float y) {
            NodeGraphNode n;
            n.id = id;
            n.type = type;
            n.x = x;
            n.y = y;
            if (const NodeTypeSpec* s = findNodeType(type)) n.params = defaultParams(*s);
            return n;
        };
        NodeGraph g;
        NodeGraphNode mIn = makeNode(1, "midi_in", 40.0f, 40.0f);
        NodeGraphNode chd = makeNode(2, "chorder", 280.0f, 40.0f);
        NodeGraphNode wt = makeNode(3, "wavetable", 520.0f, 40.0f);
        NodeGraphNode aOut = makeNode(4, "audio_output", 780.0f, 40.0f);
        NodeGraphNode shp = makeNode(5, "shape", 520.0f, 260.0f);
        NodeGraphNode vOut = makeNode(6, "output", 780.0f, 260.0f);
        g.nodes = {mIn, chd, wt, aOut, shp, vOut};
        g.cables = {
            NodeGraphCable{1, "midi", 2, "in"},
            NodeGraphCable{2, "midi", 3, "in"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{1, "env", 5, "size"},
            NodeGraphCable{5, "out", 6, "in"},
        };

        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(g, compiled, &err));
        REQUIRE(err.empty());
        REQUIRE_FALSE(nodeGraphIsStatic(g));
    }
}

TEST_CASE("SMF MIDI clip import deoverlap and AVX2 DSP finite-output & retrigger stability") {
    SECTION("Standard MIDI File byte stream converts cleanly to bar-aligned deoverlapped MidiClipData") {
        // Minimal Format 0 SMF, 96 PPQ, two overlapping C4 notes + E4 note
        const uint8_t smf[] = {
            'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
            'M', 'T', 'r', 'k', 0, 0, 0, 24,
            0x00, 0x90, 60, 100, // beat 0.0: C4 on
            0x30, 0x90, 60, 110, // beat 0.5: second C4 on before first ended
            0x30, 0x80, 60, 0,   // beat 1.0: first C4 off
            0x30, 0x90, 64, 96,  // beat 1.5: E4 on
            0x30, 0x80, 60, 0,   // beat 2.0: second C4 off
            0x00, 0xFF, 0x2F, 0x00
        };
        MidiSong song;
        std::string err;
        REQUIRE(parseMidiBytes(smf, sizeof(smf), song, &err));
        REQUIRE(err.empty());
        REQUIRE(song.notes.size() == 3);

        std::vector<MidiClipNote> rawNotes;
        for (const auto& n : song.notes) {
            rawNotes.push_back({n.pitch, n.start, n.length, n.velocity / 127.0f, 1.0f});
        }
        const auto clean = deoverlapMidiClipNotes(rawNotes, 4.0);
        REQUIRE(clean.size() == 3);
        // First C4 must be trimmed at beat 0.5 so same-pitch notes never overlap
        int c4Count = 0;
        double prevEnd = -1.0;
        for (const auto& n : clean) {
            if (n.pitch == 60) {
                if (c4Count > 0) REQUIRE(n.start >= prevEnd - 1e-6);
                prevEnd = n.start + n.length;
                ++c4Count;
            }
        }
        REQUIRE(c4Count == 2);
    }

    SECTION("Built-in Synth DSP + Freeverb + PFFFT FftAnalyzer produce finite audio under rapid retrigger & NoteOff") {
        PolySynthEngine poly;
        poly.configure(polySynthConfigFromJson(json::object()));
        FreeverbEngine rev;
        rev.configure(freeverbConfigFromJson(json::object()));
        rona::media::FftAnalyzer fft(48000);

        auto makeEv = [](ScheduledMidiEvent::Type t, uint8_t d1, uint8_t d2) {
            ScheduledMidiEvent ev{};
            ev.type = t;
            ev.data1 = d1;
            ev.data2 = d2;
            return ev;
        };

        // Same-sample NoteOff -> NoteOn retrigger + chord burst, then full NoteOff pause flush
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOn, 60, 110));
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOn, 64, 104));
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOff, 60, 0));
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOn, 60, 120)); // immediate retrigger!

        std::vector<float> bufL(1024, 0.0f);
        std::vector<float> bufR(1024, 0.0f);
        float peakActive = 0.0f;
        bool allActiveFinite = true;
        for (size_t i = 0; i < 1024; ++i) {
            const float dry = poly.renderSample(48000.0f);
            rev.processStereoSample(dry, dry, bufL[i], bufR[i]);
            if (!std::isfinite(dry) || !std::isfinite(bufL[i]) || !std::isfinite(bufR[i])) {
                allActiveFinite = false;
            }
            peakActive = std::max(peakActive, std::fabs(bufL[i]));
        }
        REQUIRE(allActiveFinite);
        REQUIRE(peakActive > 0.01f);

        fft.pushStereoPlanar(bufL.data(), bufR.data(), 1024, 1.0f);
        const auto bands = fft.bands();
        for (float b : bands) {
            REQUIRE(std::isfinite(b));
            REQUIRE(b >= 0.0f);
        }

        // Release all held notes (simulating pause/clip handover flush) and verify clean decay
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOff, 60, 0));
        poly.triggerEvent(makeEv(ScheduledMidiEvent::Type::NoteOff, 64, 0));
        float tailPeak = 0.0f;
        bool allTailFinite = true;
        for (int i = 0; i < 48000; ++i) {
            const float s = poly.renderSample(48000.0f);
            if (!std::isfinite(s)) allTailFinite = false;
            if (i >= 47000) tailPeak = std::max(tailPeak, std::fabs(s));
        }
        REQUIRE(allTailFinite);
        REQUIRE(tailPeak < 0.01f);
    }
}

TEST_CASE("Resolume-style Mirror, Cloner, and Kaleidoscope effects and Cloner node") {
    SECTION("Mirror, Cloner, and Kaleidoscope specs fit the 8-uniform D3D11 FX ABI and presets instantiate cleanly") {
        const EffectSpec* mirrorSpec = findEffectSpec("mirror");
        const EffectSpec* clonerSpec = findEffectSpec("cloner");
        const EffectSpec* kaleidoSpec = findEffectSpec("kaleidoscope");
        REQUIRE(mirrorSpec != nullptr);
        REQUIRE(clonerSpec != nullptr);
        REQUIRE(kaleidoSpec != nullptr);

        REQUIRE(mirrorSpec->category == "Geometry");
        REQUIRE(clonerSpec->category == "Geometry");
        REQUIRE(kaleidoSpec->category == "Geometry");
        REQUIRE(mirrorSpec->params.size() <= 8);
        REQUIRE(clonerSpec->params.size() <= 8);
        REQUIRE(kaleidoSpec->params.size() <= 8);

        Effect quadMirror = makeEffect(*mirrorSpec, "quad");
        REQUIRE(quadMirror.params.at("horizontal").value == Catch::Approx(1.0f));
        REQUIRE(quadMirror.params.at("vertical").value == Catch::Approx(1.0f));

        Effect radialCloner = makeEffect(*clonerSpec, "radial_ring");
        REQUIRE(radialCloner.params.at("mode").value == Catch::Approx(2.0f));
        REQUIRE(radialCloner.params.at("clones").value == Catch::Approx(8.0f));

        Effect crystalKal = makeEffect(*kaleidoSpec, "crystal_12");
        REQUIRE(crystalKal.params.at("angles").value == Catch::Approx(12.0f));
        REQUIRE(crystalKal.params.at("zoom").value == Catch::Approx(0.85f));

        // Round-trip through Clip JSON and evaluate modulation chain
        Clip clip;
        clip.effects = {quadMirror, radialCloner, crystalKal};
        clip.effects[2].params["zoom"].mod_config.mode = ModMode::CompositionFft;
        clip.effects[2].params["zoom"].mod_config.band = 0;
        clip.effects[2].params["zoom"].mod_config.gain = 1.0f;
        clip.effects[2].params["zoom"].mod_config.polarity = ModPolarity::Unipolar;
        clip.effects[2].params["zoom"].mod_config.depth = 0.8f;

        const json encoded = clip;
        const Clip restored = encoded.get<Clip>();
        REQUIRE(restored.effects.size() == 3);
        REQUIRE(restored.effects[0].kind == "mirror");
        REQUIRE(restored.effects[1].kind == "cloner");
        REQUIRE(restored.effects[2].kind == "kaleidoscope");

        ModContext ctx;
        ctx.compositionFft = {0.8f, 0.2f, 0.1f};
        const auto evaluated = evaluateEffectChain(restored.effects, ctx);
        REQUIRE(evaluated.size() == 3);
        REQUIRE(evaluated[2].params.at("zoom").value > 1.0f);
    }

    SECTION("Node Editor Cloner module compiles with audio/LFO modulation into Kaleidoscope -> Output") {
        auto makeNode = [](uint32_t id, const char* type, float x, float y) {
            NodeGraphNode n;
            n.id = id;
            n.type = type;
            n.x = x;
            n.y = y;
            if (const NodeTypeSpec* s = findNodeType(type)) n.params = defaultParams(*s);
            return n;
        };
        REQUIRE(findNodeType("cloner") != nullptr);
        NodeGraph g;
        g.nodes = {
            makeNode(1, "shape", 40.0f, 80.0f),
            makeNode(2, "lfo", 40.0f, 260.0f),
            makeNode(3, "cloner", 300.0f, 80.0f),
            makeNode(4, "kaleidoscope", 560.0f, 80.0f),
            makeNode(5, "output", 820.0f, 80.0f),
        };
        g.cables = {
            NodeGraphCable{1, "out", 3, "in"},
            NodeGraphCable{2, "out", 3, "spread"},
            NodeGraphCable{3, "out", 4, "in"},
            NodeGraphCable{4, "out", 5, "in"},
        };
        CompiledGraph compiled;
        std::string err;
        REQUIRE(compileNodeGraph(g, compiled, &err));
        REQUIRE(err.empty());
    }
}

TEST_CASE("DAW MIDI Clip fixes: probability chance, bidirectional drum GM mapping, and x2 duplicate loop") {
    SECTION("Deterministic note probability (chance) agrees across blocks and follows expected distribution") {
        for (int pass = 0; pass < 32; ++pass) {
            REQUIRE(midiClipNotePassesChance(1.0f, pass, 0, 60));
            REQUIRE_FALSE(midiClipNotePassesChance(0.0f, pass, 0, 60));
            // Same (pass, noteIdx, pitch) must always evaluate identically across NoteOn and NoteOff blocks
            const bool a = midiClipNotePassesChance(0.5f, pass, 3, 42);
            const bool b = midiClipNotePassesChance(0.5f, pass, 3, 42);
            REQUIRE(a == b);
        }
        int hits = 0;
        for (int pass = 0; pass < 400; ++pass) {
            if (midiClipNotePassesChance(0.5f, pass, 1, 60)) ++hits;
        }
        REQUIRE(hits > 140);
        REQUIRE(hits < 260);
    }

    SECTION("Bidirectional drum pad 0..15 <-> GM Drum 36..51 mapping works for drum_player, drum_synth, VST, and MIDI Out") {
        // Drum Grid (viewMode=1) pad 0 (Kick), pad 5 (Snare), pad 2 (CH), pad 3 (OH) -> GM for VST/drum_synth/midi_out
        REQUIRE(mapMidiClipPitchForInstrument(0, 1, "vst") == 36);
        REQUIRE(mapMidiClipPitchForInstrument(5, 1, "drum_synth") == 38);
        REQUIRE(mapMidiClipPitchForInstrument(2, 1, "midi_out") == 42);
        REQUIRE(mapMidiClipPitchForInstrument(3, 1, "vst") == 46);

        // GM Drum notes -> 0..15 pads for 808 drum_player
        REQUIRE(mapMidiClipPitchForInstrument(36, 1, "drum_player") == 0);
        REQUIRE(mapMidiClipPitchForInstrument(38, 1, "drum_player") == 5);
        REQUIRE(mapMidiClipPitchForInstrument(42, 1, "drum_player") == 2);
        REQUIRE(mapMidiClipPitchForInstrument(46, 1, "drum_player") == 3);

        // Piano Roll (viewMode=0) low MIDI notes on melodic synths/VSTs remain untouched
        REQUIRE(mapMidiClipPitchForInstrument(12, 0, "vst") == 12);
        REQUIRE(mapMidiClipPitchForInstrument(60, 0, "poly_synth") == 60);
    }

    SECTION("duplicateMidiClipLoop (x2) doubles loop length and copies notes into second half up to 64 beats") {
        MidiClipData src;
        src.length_beats = 4.0f;
        src.notes = {
            {60, 0.0, 1.0, 0.9f, 1.0f},
            {64, 2.0, 0.5, 0.8f, 0.75f},
        };
        const MidiClipData x2 = duplicateMidiClipLoop(src, 64.0f);
        REQUIRE(x2.length_beats == Catch::Approx(8.0f));
        REQUIRE(x2.notes.size() == 4);
        REQUIRE(x2.notes[2].pitch == 60);
        REQUIRE(x2.notes[2].start == Catch::Approx(4.0));
        REQUIRE(x2.notes[3].pitch == 64);
        REQUIRE(x2.notes[3].start == Catch::Approx(6.0));
        REQUIRE(x2.notes[3].chance == Catch::Approx(0.75f));

        // Capped at maxBeats = 64.0f (16 Bars)
        MidiClipData maxClip = x2;
        maxClip.length_beats = 64.0f;
        const MidiClipData capped = duplicateMidiClipLoop(maxClip, 64.0f);
        REQUIRE(capped.length_beats == Catch::Approx(64.0f));
    }
}

TEST_CASE("External control protocols (OSC 1.0, Art-Net DMX512, MIDI CC resolver) and Multi-Deck serialization") {
    SECTION("parseOscPacket decodes single float, int, bool, and nested #bundle OSC packets") {
        // "/rona/slider\0\0\0\0" (16 bytes) + ",f\0\0" (4 bytes) + 0.75f BE (0x3F400000)
        const uint8_t oscFloat[] = {
            '/', 'r', 'o', 'n', 'a', '/', 's', 'l', 'i', 'd', 'e', 'r', 0, 0, 0, 0,
            ',', 'f', 0, 0,
            0x3F, 0x40, 0x00, 0x00
        };
        std::vector<std::pair<std::string, float>> msgs;
        REQUIRE(parseOscPacket(oscFloat, sizeof(oscFloat), msgs));
        REQUIRE(msgs.size() == 1);
        REQUIRE(msgs[0].first == "/rona/slider");
        REQUIRE(msgs[0].second == Catch::Approx(0.75f));

        // "#bundle\0" + 8-byte timetag + 4-byte size (24) + oscFloat
        uint8_t bundle[16 + 4 + sizeof(oscFloat)]{};
        std::memcpy(bundle, "#bundle\0", 8);
        bundle[16] = 0;
        bundle[17] = 0;
        bundle[18] = 0;
        bundle[19] = sizeof(oscFloat);
        std::memcpy(bundle + 20, oscFloat, sizeof(oscFloat));

        std::vector<std::pair<std::string, float>> bundleMsgs;
        REQUIRE(parseOscPacket(bundle, sizeof(bundle), bundleMsgs));
        REQUIRE(bundleMsgs.size() == 1);
        REQUIRE(bundleMsgs[0].first == "/rona/slider");
        REQUIRE(bundleMsgs[0].second == Catch::Approx(0.75f));
    }

    SECTION("parseArtNetDmxPacket decodes OpDmx 0x5000 universe 0 channels") {
        uint8_t artnet[18 + 8]{};
        std::memcpy(artnet, "Art-Net\0", 8);
        artnet[8] = 0x00;  // OpDmx LE low
        artnet[9] = 0x50;  // OpDmx LE high (0x5000)
        artnet[10] = 0x00; // ProtVer BE high
        artnet[11] = 14;   // ProtVer BE low (14)
        artnet[14] = 0;    // Universe 0
        artnet[15] = 0;
        artnet[16] = 0;    // Length BE high
        artnet[17] = 8;    // Length BE low (8 channels)
        artnet[18] = 255;  // Ch 1 = 100%
        artnet[19] = 128;  // Ch 2 = ~50%

        uint16_t uni = 99;
        const uint8_t* ch = nullptr;
        size_t count = 0;
        REQUIRE(parseArtNetDmxPacket(artnet, sizeof(artnet), uni, ch, count));
        REQUIRE(uni == 0);
        REQUIRE(count == 8);
        REQUIRE(ch[0] == 255);
        REQUIRE(ch[1] == 128);
    }

    SECTION("setExternalControlResolver routes per-slider MIDI CC / OSC / DMX values into evaluateModulation") {
        setExternalControlResolver([](const ModConfig& cfg) -> float {
            if (cfg.external == ExternalKind::Midi && cfg.midiChannel == 2 && cfg.midiCc == 74)
                return 0.5f;
            if (cfg.external == ExternalKind::Osc && cfg.oscAddress == "/layer1/opacity")
                return 0.8f;
            if (cfg.external == ExternalKind::Dmx && cfg.dmxChannel == 12)
                return 0.25f;
            return 0.0f;
        });

        ModContext ctx;
        ModConfig ccCfg;
        ccCfg.mode = ModMode::ExternalControl;
        ccCfg.external = ExternalKind::Midi;
        ccCfg.midiChannel = 2;
        ccCfg.midiCc = 74;
        ccCfg.min = 0.0f;
        ccCfg.max = 100.0f;
        ccCfg.modMin = 0.0f;
        ccCfg.modMax = 100.0f;
        REQUIRE(evaluateModulation(ccCfg, ctx) == Catch::Approx(50.0f));

        ModConfig oscCfg = ccCfg;
        oscCfg.external = ExternalKind::Osc;
        oscCfg.oscAddress = "/layer1/opacity";
        REQUIRE(evaluateModulation(oscCfg, ctx) == Catch::Approx(80.0f));

        ModConfig dmxCfg = ccCfg;
        dmxCfg.external = ExternalKind::Dmx;
        dmxCfg.dmxChannel = 12;
        REQUIRE(evaluateModulation(dmxCfg, ctx) == Catch::Approx(25.0f));

        setExternalControlResolver(nullptr);
    }

    SECTION("Multi-Deck composition state and Dashboard Links 1..8 round-trip through JSON") {
        Composition comp = Composition::create_default();
        comp.dashboard = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f};
        Deck d2;
        d2.name = "Show Finale";
        d2.columns = {Column{"Intro"}, Column{"Drop"}};
        d2.clips.resize(comp.layers.size());
        Clip c;
        c.id = 777;
        c.name = "Finale Clip";
        d2.clips[0].push_back(c);
        comp.decks.push_back(d2);
        comp.current_deck = 1;

        const json encoded = comp;
        const Composition restored = encoded.get<Composition>();
        REQUIRE(restored.decks.size() == comp.decks.size());
        REQUIRE(restored.current_deck == 1);
        REQUIRE(restored.decks.back().name == "Show Finale");
        REQUIRE(restored.decks.back().clips[0][0].has_value());
        REQUIRE(restored.decks.back().clips[0][0]->name == "Finale Clip");
        REQUIRE(restored.dashboard[7] == Catch::Approx(0.8f));
    }
}

TEST_CASE("SVG node documents sync from their live files") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-svg-sync-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path liveFile = dir / "node-3.svg";
    const std::string edited =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1280 720\">"
        "<rect width=\"1280\" height=\"720\" fill=\"#101314\"/>"
        "<polygon points=\"100,100 900,300 300,600\" fill=\"#FF9F0A\"/></svg>";
    {
        std::ofstream out(liveFile, std::ios::binary);
        out << edited;
    }
    const json graph = json{
        {"version", 1},
        {"nodes",
         json::array({json{{"id", 3},
                           {"type", "svg"},
                           {"params", json::object()},
                           {"data", json{{"svg_document", "old document"},
                                         {"svg_path", liveFile.string()}}}},
                      json{{"id", 4},
                           {"type", "svg"},
                           {"params", json::object()},
                           {"data", json{{"svg_document", "kept"}}}}})},
        {"cables", json::array()}};

    SECTION("object graph") {
        json objectGraph = graph;
        REQUIRE(syncSvgDocumentsFromFiles(objectGraph));
        const json& node = objectGraph["nodes"][0];
        REQUIRE(node["data"]["svg_document"].get<std::string>() == edited);
        REQUIRE(objectGraph["nodes"][1]["data"]["svg_document"].get<std::string>() == "kept");
        REQUIRE_FALSE(syncSvgDocumentsFromFiles(objectGraph));
    }

    SECTION("serialized graph") {
        json stringGraph = graph.dump();
        REQUIRE(syncSvgDocumentsFromFiles(stringGraph));
        REQUIRE(stringGraph.is_string());
        const NodeGraph decoded = NodeGraph::fromJson(json::parse(stringGraph.get<std::string>()));
        REQUIRE(decoded.nodes.size() == 2);
        REQUIRE(decoded.nodes[0].data["svg_document"].get<std::string>() == edited);
    }

    fs::remove_all(dir, ec);
}

TEST_CASE("Resolume OSC encoders produce padded big-endian messages") {
    // Resolume's tempo OSC address is /composition/tempocontroller/tempo and takes a
    // normalised float (0..1 over the 20..500 BPM range), not raw BPM.
    const auto tempo = encodeOscFloat("/composition/tempocontroller/tempo", 0.209375f);
    REQUIRE(tempo.size() % 4 == 0);
    REQUIRE(tempo.size() == 36 + 4 + 4); // 36-byte address, ",f\0\0", float
    REQUIRE(std::string(reinterpret_cast<const char*>(tempo.data())) ==
            "/composition/tempocontroller/tempo");
    REQUIRE(tempo[36] == static_cast<uint8_t>(','));
    REQUIRE(tempo[37] == static_cast<uint8_t>('f'));
    REQUIRE(tempo[38] == 0);
    REQUIRE(tempo[39] == 0);
    REQUIRE(tempo[40] == 0x3E);
    REQUIRE(tempo[41] == 0x56);
    REQUIRE(tempo[42] == 0x66);
    REQUIRE(tempo[43] == 0x66);

    const auto clip = encodeOscFloat("/composition/layers/1/clips/2/connect", 1.0f);
    REQUIRE(clip.size() % 4 == 0);
    REQUIRE(clip[clip.size() - 4] == 0x3F);
    REQUIRE(clip[clip.size() - 3] == 0x80);

    const auto integer = encodeOscInt("/test", 7);
    REQUIRE(integer.size() == 8 + 4 + 4);
    REQUIRE(integer.back() == 7);

    const auto text = encodeOscString("/test", "ab");
    REQUIRE(text.size() % 4 == 0);
    REQUIRE(text[text.size() - 4] == static_cast<uint8_t>('a'));
    REQUIRE(text[text.size() - 3] == static_cast<uint8_t>('b'));
    REQUIRE(text[text.size() - 2] == 0);
    REQUIRE(text[text.size() - 1] == 0);
}

TEST_CASE("Switching decks keeps active clips playing until triggered in the selected deck") {
    Composition comp = Composition::create_default();
    comp.decks.clear();

    Deck deckA;
    deckA.name = "Deck A";
    deckA.columns = {Column{"Column 1"}};
    deckA.clips.resize(comp.layers.size());
    for (auto& row : deckA.clips) row.resize(1);
    Clip clipA;
    clipA.id = 101;
    clipA.name = "Deck A Clip";
    deckA.clips[0][0] = clipA;

    Deck deckB = deckA;
    deckB.name = "Deck B";
    Clip clipB;
    clipB.id = 202;
    clipB.name = "Deck B Clip";
    deckB.clips[0][0] = clipB;

    comp.decks = {deckA, deckB};
    // The selected/visible deck is B, while layer 1 is still playing deck A's clip.
    comp.current_deck = 1;
    comp.columns = deckB.columns;
    comp.layers[0].clips.resize(1);
    comp.layers[0].clips[0] = clipB;

    rona::render::MixState mix;
    mix.comp = &comp;
    mix.layers.assign(comp.layers.size(), rona::render::LayerRuntime{});
    rona::render::LayerRuntime playing;
    playing.active = 0;
    playing.active_deck = 0;
    playing.clip_id = clipA.id;
    playing.generation = 7;
    mix.layers[0] = playing;

    // Row 0 of Deck B is the visible clip, but the active clip must still resolve to Deck A.
    REQUIRE(rona::render::activeClipFor(comp, playing, 0) != nullptr);
    REQUIRE(rona::render::activeClipFor(comp, playing, 0)->id == 101);
    REQUIRE_FALSE(rona::render::runtimeActiveInDeck(playing, comp.current_deck, 0));
    REQUIRE_FALSE(rona::render::runtimeActiveInCurrentDeck(playing, comp.current_deck));
    REQUIRE(rona::render::runtimeActiveInDeck(playing, 0, 0));

    const rona::render::MixView view = rona::render::takeView(mix);
    REQUIRE(view.layers.size() == comp.layers.size());
    REQUIRE(view.layers[0].clip.has_value());
    REQUIRE(view.layers[0].clip->id == 101);

    // Triggering the selected deck's clip replaces the active clip with Deck B's clip.
    rona::render::LayerRuntime triggered = playing;
    triggered.active_deck = comp.current_deck;
    triggered.clip_id = clipB.id;
    triggered.generation++;
    REQUIRE(rona::render::activeClipFor(comp, triggered, 0) != nullptr);
    REQUIRE(rona::render::activeClipFor(comp, triggered, 0)->id == 202);
    REQUIRE(rona::render::runtimeActiveInDeck(triggered, comp.current_deck, 0));
    mix.layers[0] = triggered;
    const rona::render::MixView afterTrigger = rona::render::takeView(mix);
    REQUIRE(afterTrigger.layers[0].clip.has_value());
    REQUIRE(afterTrigger.layers[0].clip->id == 202);
}

TEST_CASE("Clip audio editor state is frame/beat based and round-trips JSON") {
    Clip clip;
    clip.id = 42;
    clip.name = "Audio Editor Clip";
    auto& edit = clip.audio_edit;
    edit.source_sample_rate = 48000.0;
    edit.source_frames = 96000;
    edit.source_offset_frames = 4800.0;
    edit.source_length_frames = 48000;
    edit.clip_length_beats = 4.0;
    edit.warp_enabled = true;
    edit.warp_mode = "re-pitch";
    edit.warp_bpm = 128.5;
    edit.warp_beats = 4.0;
    edit.warp_play_start = 0.5;
    edit.warp_play_end = 3.5;
    edit.warp_markers = {{4800.0, 0.0}, {24000.0, 2.0}, {52800.0, 4.0}};
    edit.adsr = AudioAdsr{0.25, 0.5, 0.75, 0.6f};
    edit.volume_envelope = {{0.0, 1.0f, 0.0f}, {4.0, 0.5f, -0.25f}};
    edit.pan_envelope = {{0.0, 0.0f, 0.0f}, {4.0, -0.5f, 0.25f}};

    const json encoded = clip;
    REQUIRE(encoded.contains("audio_edit"));
    const Clip decoded = encoded.get<Clip>();
    REQUIRE(decoded.audio_edit == clip.audio_edit);
    REQUIRE(decoded.audio_edit.warp_markers.size() == 3);
    REQUIRE(decoded.audio_edit.warp_markers[1].source_frame == Catch::Approx(24000.0));
    REQUIRE(decoded.audio_edit.warp_markers[1].beat == Catch::Approx(2.0));
    REQUIRE(decoded.audio_edit.adsr.sustain == Catch::Approx(0.6f));
    REQUIRE(decoded.audio_edit.volume_envelope[1].curve == Catch::Approx(-0.25f));

    // Old projects have no audio_edit key; default clips do not emit one.
    json legacy = encoded;
    legacy.erase("audio_edit");
    const Clip loadedLegacy = legacy.get<Clip>();
    REQUIRE(loadedLegacy.audio_edit == ClipAudioEdit{});
    const json plain = Clip{};
    REQUIRE_FALSE(plain.contains("audio_edit"));

    // Normalization sorts markers/envelope points and clamps monotonic beats.
    ClipAudioEdit messy;
    messy.source_offset_frames = -10.0;
    messy.warp_markers = {{10.0, 3.0}, {0.0, 1.0}, {20.0, 2.0}};
    messy.volume_envelope = {{4.0, 0.5f, 0.0f}, {-1.0, 1.0f, 0.0f}};
    messy.adsr.sustain = 2.0f;
    normalizeClipAudioEdit(messy);
    REQUIRE(messy.source_offset_frames == Catch::Approx(0.0));
    REQUIRE(messy.warp_markers.size() == 3);
    REQUIRE(messy.warp_markers[0].beat == Catch::Approx(1.0));
    REQUIRE(messy.warp_markers[1].beat == Catch::Approx(3.0));
    REQUIRE(messy.warp_markers[2].beat == Catch::Approx(3.0));
    REQUIRE(messy.warp_beats == Catch::Approx(3.0));
    REQUIRE(messy.volume_envelope[0].beat == Catch::Approx(0.0));
    REQUIRE(messy.adsr.sustain == Catch::Approx(1.0f));

    // Frame/beat mapping and clip tempo derived from the marker map.
    const std::vector<AudioWarpMarker> markers{{0.0, 0.0}, {48000.0, 4.0}};
    REQUIRE(audioWarpSourceToBeat(markers, 24000.0) == Catch::Approx(2.0));
    REQUIRE(audioWarpBeatToSource(markers, 1.0) == Catch::Approx(12000.0));
    REQUIRE(audioWarpSourceToBeat(markers, -1.0) == Catch::Approx(0.0));
    REQUIRE(audioWarpBeatToSource(markers, 99.0) == Catch::Approx(48000.0));
    REQUIRE(audioWarpTempoBpm(markers, 48000.0) == Catch::Approx(240.0));
    REQUIRE(audioWarpTempoBpm({}, 48000.0) == Catch::Approx(0.0));

    // ADSR shape matches the engine contract.
    const AudioAdsr adsr{1.0, 1.0, 1.0, 0.5f};
    REQUIRE(adsr.gainAt(0.0, 4.0) == Catch::Approx(0.0));
    REQUIRE(adsr.gainAt(0.5, 4.0) == Catch::Approx(0.5));
    REQUIRE(adsr.gainAt(1.0, 4.0) == Catch::Approx(1.0));
    REQUIRE(adsr.gainAt(1.5, 4.0) == Catch::Approx(0.75));
    REQUIRE(adsr.gainAt(2.5, 4.0) == Catch::Approx(0.5));
    REQUIRE(adsr.gainAt(3.5, 4.0) == Catch::Approx(0.25));
    REQUIRE(adsr.gainAt(4.0, 4.0) == Catch::Approx(0.0));
    REQUIRE(AudioAdsr{}.isIdentity());
    REQUIRE(AudioAdsr{}.gainAt(1.0, 4.0) == Catch::Approx(1.0));
    const AudioAdsr fitted = AudioAdsr{3.0, 3.0, 3.0, 0.4f}.fitted(4.0);
    REQUIRE(fitted.attack_beats == Catch::Approx(3.0));
    REQUIRE(fitted.decay_beats == Catch::Approx(1.0));
    REQUIRE(fitted.release_beats == Catch::Approx(0.0));

    // Clip envelope evaluation: hold at both ends, interpolate linearly between points,
    // and apply the segment-start curve exponent (exp2(curve)).
    REQUIRE(audioEnvelopeValue({}, 1.0, 0.7f) == Catch::Approx(0.7f));
    const std::vector<AudioEnvelopePoint> linearEnv{{0.0, 0.0f, 0.0f}, {2.0, 1.0f, 0.0f}};
    REQUIRE(audioEnvelopeValue(linearEnv, -1.0, 9.0f) == Catch::Approx(0.0f));
    REQUIRE(audioEnvelopeValue(linearEnv, 0.0, 9.0f) == Catch::Approx(0.0f));
    REQUIRE(audioEnvelopeValue(linearEnv, 0.5, 9.0f) == Catch::Approx(0.25f));
    REQUIRE(audioEnvelopeValue(linearEnv, 1.0, 9.0f) == Catch::Approx(0.5f));
    REQUIRE(audioEnvelopeValue(linearEnv, 2.0, 9.0f) == Catch::Approx(1.0f));
    REQUIRE(audioEnvelopeValue(linearEnv, 7.0, 9.0f) == Catch::Approx(1.0f));
    REQUIRE(audioEnvelopeValue(linearEnv, std::numeric_limits<double>::quiet_NaN(), 9.0f) ==
            Catch::Approx(9.0f));
    const std::vector<AudioEnvelopePoint> curvedUp{{0.0, 0.0f, 1.0f}, {2.0, 1.0f, 0.0f}};
    REQUIRE(audioEnvelopeValue(curvedUp, 1.0, 9.0f) == Catch::Approx(0.25f));
    const std::vector<AudioEnvelopePoint> curvedDown{{0.0, 0.0f, -1.0f}, {2.0, 1.0f, 0.0f}};
    REQUIRE(audioEnvelopeValue(curvedDown, 1.0, 9.0f) == Catch::Approx(0.70710678f));
    // Only the starting point's curve shapes its outgoing segment.
    const std::vector<AudioEnvelopePoint> twoSegments{
        {0.0, 0.0f, 0.0f}, {1.0, 1.0f, 1.0f}, {2.0, 0.0f, 0.0f}};
    REQUIRE(audioEnvelopeValue(twoSegments, 0.5, 9.0f) == Catch::Approx(0.5f));
    REQUIRE(audioEnvelopeValue(twoSegments, 1.5, 9.0f) == Catch::Approx(0.75f));
    const std::vector<AudioEnvelopePoint> repeatedBeat{{0.0, 0.2f, 0.0f}, {1.0, 0.4f, 0.0f},
                                                       {1.0, 0.8f, 0.0f}, {2.0, 1.0f, 0.0f}};
    REQUIRE(audioEnvelopeValue(repeatedBeat, 1.0, 9.0f) == Catch::Approx(0.4f));
    REQUIRE(audioEnvelopeValue(repeatedBeat, 1.5, 9.0f) == Catch::Approx(0.9f));

    // Combined clip shape at a beat: ADSR x volume envelope, pan envelope additive to the
    // clip/layer pan base (clamped to -1..+1).
    REQUIRE(audioEnvelopeValue({{0.0, 0.5f, 0.0f}, {4.0, 1.0f, 0.0f}}, 1.5, 1.0f) ==
            Catch::Approx(0.6875f));
    REQUIRE(adsr.gainAt(1.5, 4.0) * audioEnvelopeValue({{0.0, 0.5f, 0.0f}, {4.0, 1.0f, 0.0f}},
                                                       1.5, 1.0f) ==
            Catch::Approx(0.515625));
    REQUIRE(std::clamp(0.25 + static_cast<double>(audioEnvelopeValue(
                                    {{0.0, 0.5f, 0.0f}, {4.0, -0.5f, 0.0f}}, 0.0, 0.0f)),
                       0.0, 1.0) == Catch::Approx(0.75));

    // Only clips carrying editor state are routed through the RONA audio engine; legacy
    // untouched clips keep the native OBS playback path.
    REQUIRE_FALSE(clipUsesAudioEditor(ClipAudioEdit{}));
    auto usesWith = [](auto mutate) {
        ClipAudioEdit e;
        mutate(e);
        return clipUsesAudioEditor(e);
    };
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.source_frames = 48000; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.source_offset_frames = 128.0; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.source_length_frames = 24000; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.warp_enabled = true; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.warp_markers = {{0.0, 0.0}}; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.adsr.attack_beats = 0.25; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.adsr.release_beats = 0.5; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.adsr.sustain = 0.5f; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.volume_envelope = {{0.0, 0.5f, 0.0f}}; }));
    REQUIRE(usesWith([](ClipAudioEdit& e) { e.pan_envelope = {{0.0, 0.2f, 0.0f}}; }));
}

TEST_CASE("Project archive round-trips clip audio-editor warp state and media") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-audio-edit-project-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path media = dir / "clip.wav";
    {
        std::ofstream file(media, std::ios::binary);
        file << "fake wav bytes";
    }
    const fs::path project = dir / "audio-edit.rona";

    auto comp = Composition::create_default();
    comp.bpm = 132.0f;
    Clip clip;
    clip.id = 77;
    clip.name = "Warped Loop";
    clip.source = json{{"type", "obs"},
                       {"id", "ffmpeg_source"},
                       {"settings", {{"local_file", media.string()}, {"looping", true}}}};
    clip.media_secs = 2.0;
    clip.in_point = 0.25f;
    clip.out_point = 1.75f;
    clip.pitch = 1.25f;
    auto& edit = clip.audio_edit;
    edit.source_sample_rate = 48000.0;
    edit.source_frames = 96000;
    edit.source_offset_frames = 12000.0;
    edit.source_length_frames = 72000;
    edit.clip_length_beats = 4.0;
    edit.warp_enabled = true;
    edit.warp_mode = "re-pitch";
    edit.warp_bpm = 126.0;
    edit.warp_beats = 4.0;
    edit.warp_play_start = 0.5;
    edit.warp_play_end = 3.5;
    edit.warp_markers = {{0.0, 0.0}, {12000.0, 0.5}, {48000.0, 2.0}, {96000.0, 4.0}};
    edit.adsr = AudioAdsr{0.25, 0.5, 0.75, 0.6f};
    edit.volume_envelope = {{0.0, 0.8f, 0.0f}, {4.0, 1.0f, 0.5f}};
    edit.pan_envelope = {{0.0, -0.25f, 0.0f}, {4.0, 0.25f, 0.0f}};
    comp.layers[0].clips[0] = clip;

    REQUIRE(saveProject(project.string(), comp).ok);
    Composition loaded;
    REQUIRE(loadProject(project.string(), loaded).ok);
    REQUIRE(loaded.bpm == Catch::Approx(132.0f));
    REQUIRE(loaded.layers[0].clips[0].has_value());
    const Clip& restored = *loaded.layers[0].clips[0];
    REQUIRE(restored.id == 77);
    REQUIRE(restored.audio_edit == edit);
    REQUIRE(restored.audio_edit.warp_enabled);
    REQUIRE(restored.audio_edit.warp_mode == "re-pitch");
    REQUIRE(restored.audio_edit.warp_bpm == Catch::Approx(126.0));
    REQUIRE(restored.audio_edit.warp_play_start == Catch::Approx(0.5));
    REQUIRE(restored.audio_edit.warp_play_end == Catch::Approx(3.5));
    REQUIRE(restored.audio_edit.warp_markers.size() == 4);
    REQUIRE(restored.audio_edit.warp_markers[2].source_frame == Catch::Approx(48000.0));
    REQUIRE(restored.audio_edit.warp_markers[2].beat == Catch::Approx(2.0));
    REQUIRE(restored.audio_edit.adsr.sustain == Catch::Approx(0.6f));
    REQUIRE(restored.audio_edit.volume_envelope.size() == 2);
    REQUIRE(restored.audio_edit.pan_envelope[1].curve == Catch::Approx(0.0f));
    REQUIRE(restored.in_point == Catch::Approx(0.25f));
    REQUIRE(restored.out_point == Catch::Approx(1.75f));
    REQUIRE(restored.pitch == Catch::Approx(1.25f));
    REQUIRE(audioWarpValid(restored.audio_edit));
    REQUIRE(audioWarpPlayLen(restored.audio_edit) == Catch::Approx(3.0));
    // The packaged media is extracted and the source path rewritten.
    const std::string restoredFile = restored.source.at("settings").at("local_file")
                                         .get<std::string>();
    REQUIRE(fs::exists(restoredFile));
    fs::remove_all(dir, ec);
}

namespace audio_edit_test {

class StereoPcm : public rona::media::PcmReader {
public:
    static constexpr int kRate = 48000;

    explicit StereoPcm(std::vector<float> mono)
        : left_(std::move(mono)), right_(left_) {}
    StereoPcm(std::vector<float> left, std::vector<float> right)
        : left_(std::move(left)), right_(std::move(right)) {}

    int sampleRate() const override { return kRate; }
    int channels() const override { return 2; }
    int64_t frames() const override { return static_cast<int64_t>(left_.size()); }
    void read(int channel, int64_t startFrame, int count, float* out) const override {
        std::fill(out, out + count, 0.0f);
        const auto& src = channel == 0 ? left_ : right_;
        for (int i = 0; i < count; ++i) {
            const int64_t frame = startFrame + i;
            if (frame >= 0 && frame < static_cast<int64_t>(src.size()))
                out[i] = src[static_cast<size_t>(frame)];
        }
    }

private:
    std::vector<float> left_;
    std::vector<float> right_;
};

} // namespace audio_edit_test

TEST_CASE("Audio peak and RMS cache builds blocks and answers range queries") {
    using namespace rona::media;
    std::vector<float> signal(1200, 0.0f);
    for (int i = 0; i < 512; ++i) signal[static_cast<size_t>(i)] = (i % 2 == 0) ? -0.5f : 0.25f;
    for (int i = 512; i < 1024; ++i) signal[static_cast<size_t>(i)] = 0.5f;
    const audio_edit_test::StereoPcm pcm(std::move(signal));

    const AudioPeaks peaks = buildAudioPeaks(pcm);
    REQUIRE(peaks.valid());
    REQUIRE(peaks.frames == 1200);
    REQUIRE(peaks.sampleRate == 48000);
    REQUIRE(peaks.blockCount() == 3);
    REQUIRE(peaks.min_values[0] == Catch::Approx(-0.5f));
    REQUIRE(peaks.max_values[0] == Catch::Approx(0.25f));
    REQUIRE(peaks.rms_values[0] == Catch::Approx(0.3952847f));
    REQUIRE(peaks.min_values[1] == Catch::Approx(0.5f));
    REQUIRE(peaks.max_values[1] == Catch::Approx(0.5f));
    REQUIRE(peaks.rms_values[1] == Catch::Approx(0.5f));
    REQUIRE(peaks.min_values[2] == Catch::Approx(0.0f));
    REQUIRE(peaks.max_values[2] == Catch::Approx(0.0f));
    REQUIRE(peaks.rms_values[2] == Catch::Approx(0.0f));

    // Partial range: exact edge scan around whole table blocks.
    const AudioPeakBucket partial = audioPeakRange(pcm, peaks, 256, 768);
    REQUIRE(partial.min_value == Catch::Approx(-0.5f));
    REQUIRE(partial.max_value == Catch::Approx(0.5f));
    REQUIRE(partial.rms == Catch::Approx(0.4506939f));
    REQUIRE(partial.rms == Catch::Approx(
        std::sqrt((256.0 * 0.15625 + 256.0 * 0.25) / 512.0)));

    const auto columns = queryAudioPeaks(pcm, peaks, 0, 1024, 2);
    REQUIRE(columns.size() == 2);
    REQUIRE(columns[0].min_value == Catch::Approx(-0.5f));
    REQUIRE(columns[0].max_value == Catch::Approx(0.25f));
    REQUIRE(columns[1].min_value == Catch::Approx(0.5f));
    REQUIRE(columns[1].max_value == Catch::Approx(0.5f));
    REQUIRE(queryAudioPeaks(pcm, peaks, 100, 100, 2).empty());
    REQUIRE(queryAudioPeaks(pcm, peaks, 0, 100, 0).empty());

    // Stereo mid: opposite phases cancel to silence.
    audio_edit_test::StereoPcm antiPhase(std::vector<float>(1024, 0.75f),
                                         std::vector<float>(1024, -0.75f));
    const AudioPeaks silent = buildAudioPeaks(antiPhase);
    REQUIRE(silent.valid());
    REQUIRE(silent.max_values[0] == Catch::Approx(0.0f));
    REQUIRE(silent.rms_values[0] == Catch::Approx(0.0f));
}

TEST_CASE("Tempo and transient detection find clicks in decoded audio") {
    using namespace rona::media;
    std::vector<float> samples(192000, 0.0f); // 4 seconds at 48 kHz
    const int hz = 1000;
    const double pi = 3.14159265358979323846;
    for (int k = 0; k < 8; ++k) {
        const int start = 4800 + k * 24000; // every 120 BPM beat, 0.5 s
        for (int n = 0; n < 720; ++n) {
            samples[static_cast<size_t>(start + n)] =
                static_cast<float>(0.9 * std::sin(2.0 * pi * hz * n / 48000.0) *
                                   std::exp(-static_cast<double>(n) / 192.0));
        }
    }
    const audio_edit_test::StereoPcm clicks(std::move(samples));
    const double bpm = detectTempo(clicks, 0, clicks.frames(), 48000.0);
    REQUIRE(bpm == Catch::Approx(120.0).margin(1.0));

    const auto transients = detectTransients(clicks, 0, clicks.frames(), 48000.0, 256);
    REQUIRE(transients.size() >= 7);
    REQUIRE(transients.front() == Catch::Approx(4800.0).margin(480.0));
    REQUIRE(transients[1] - transients[0] == Catch::Approx(24000.0).margin(480.0));
    for (size_t i = 1; i < transients.size(); ++i)
        REQUIRE(transients[i] > transients[i - 1]);
    REQUIRE(detectTransients(clicks, 0, clicks.frames(), 48000.0, 3).size() == 3);

    const audio_edit_test::StereoPcm silence(std::vector<float>(48000, 0.0f));
    REQUIRE(detectTempo(silence, 0, silence.frames(), 48000.0) == Catch::Approx(0.0));
    REQUIRE(detectTransients(silence, 0, silence.frames(), 48000.0).empty());
    const audio_edit_test::StereoPcm constant(std::vector<float>(48000, 0.5f));
    REQUIRE(detectTempo(constant, 0, constant.frames(), 48000.0) == Catch::Approx(0.0));
}

TEST_CASE("Audio warp helpers initialise, trim, scale tempo and pin transients") {
    ClipAudioEdit edit;
    REQUIRE_FALSE(audioWarpValid(edit));
    REQUIRE_FALSE(audioWarpInitFromRange(edit, 0.0, 96000.0, 0.0, 120.0));
    REQUIRE_FALSE(audioWarpInitFromRange(edit, 0.0, 48000.0, 48000.0, 0.0));
    REQUIRE(audioWarpTempoMarkers(0.0, 0.0, 48000.0, 120.0).empty());

    // 2 seconds at 120 BPM = 4 beats, spanning source frames [4800, 100800).
    REQUIRE(audioWarpInitFromRange(edit, 4800.0, 100800.0, 48000.0, 120.0));
    REQUIRE(audioWarpValid(edit));
    REQUIRE(edit.warp_enabled);
    REQUIRE(edit.warp_bpm == Catch::Approx(120.0));
    REQUIRE(edit.warp_markers.size() == 2);
    REQUIRE(edit.warp_markers[0].source_frame == Catch::Approx(4800.0));
    REQUIRE(edit.warp_markers[0].beat == Catch::Approx(0.0));
    REQUIRE(edit.warp_markers[1].source_frame == Catch::Approx(100800.0));
    REQUIRE(edit.warp_markers[1].beat == Catch::Approx(4.0));
    REQUIRE(edit.warp_beats == Catch::Approx(4.0));
    REQUIRE(audioWarpPlayEnd(edit) == Catch::Approx(4.0));
    REQUIRE(audioWarpPlayLen(edit) == Catch::Approx(4.0));
    double rangeStart = 0.0;
    double rangeEnd = 0.0;
    REQUIRE(audioWarpPlayedSourceRange(edit, rangeStart, rangeEnd));
    REQUIRE(rangeStart == Catch::Approx(4800.0));
    REQUIRE(rangeEnd == Catch::Approx(100800.0));

    // Trim the played window to beats [1, 3) -> source frames [28800, 76800).
    edit.warp_play_start = 1.0;
    edit.warp_play_end = 3.0;
    normalizeClipAudioEdit(edit);
    REQUIRE(audioWarpPlayEnd(edit) == Catch::Approx(3.0));
    REQUIRE(audioWarpPlayLen(edit) == Catch::Approx(2.0));
    REQUIRE(audioWarpPlayedSourceRange(edit, rangeStart, rangeEnd));
    REQUIRE(rangeStart == Catch::Approx(28800.0));
    REQUIRE(rangeEnd == Catch::Approx(76800.0));

    // Halve the clip tempo: beats and window scale so the same audio stays anchored.
    REQUIRE(audioWarpSetBpm(edit, 60.0));
    REQUIRE(edit.warp_bpm == Catch::Approx(60.0));
    REQUIRE(edit.warp_markers[1].beat == Catch::Approx(2.0));
    REQUIRE(edit.warp_beats == Catch::Approx(2.0));
    REQUIRE(edit.warp_play_start == Catch::Approx(0.5));
    REQUIRE(edit.warp_play_end == Catch::Approx(1.5));
    REQUIRE(audioWarpPlayLen(edit) == Catch::Approx(1.0));
    REQUIRE(edit.warp_markers[0].source_frame == Catch::Approx(4800.0));

    // Invalid warp states are rejected.
    ClipAudioEdit broken;
    broken.warp_enabled = true;
    broken.warp_markers = {{100.0, 0.0}};
    REQUIRE_FALSE(audioWarpValid(broken));
    broken.warp_markers = {{100.0, 0.0}, {50.0, 1.0}};
    REQUIRE_FALSE(audioWarpValid(broken));

    // Pin detected transients onto a 1/16 grid using the anchor map.
    const std::vector<AudioWarpMarker> base{{0.0, 0.0}, {96000.0, 4.0}};
    const auto pinned = audioWarpPinTransients(
        base, {96000.0, 47500.0, 24000.0, 47000.0, 1000.0, 100.0});
    REQUIRE(pinned.size() == 4);
    REQUIRE(pinned[0].source_frame == Catch::Approx(0.0));
    REQUIRE(pinned[0].beat == Catch::Approx(0.0));
    REQUIRE(pinned[1].source_frame == Catch::Approx(24000.0));
    REQUIRE(pinned[1].beat == Catch::Approx(1.0));
    REQUIRE(pinned[2].source_frame == Catch::Approx(47000.0));
    REQUIRE(pinned[2].beat == Catch::Approx(2.0));
    REQUIRE(pinned[3].source_frame == Catch::Approx(96000.0));
    REQUIRE(pinned[3].beat == Catch::Approx(4.0));

    // Cap interior markers at maxMarkers - 2.
    std::vector<double> many;
    for (int i = 1; i < 20; ++i) many.push_back(static_cast<double>(i) * 4000.0);
    const auto capped = audioWarpPinTransients(base, many, 0.25, 6);
    REQUIRE(capped.size() == 6);
    REQUIRE(capped.back().source_frame == Catch::Approx(96000.0));
    REQUIRE(audioWarpPinTransients({base.front()}, {24000.0}).size() == 1);
}

TEST_CASE("Warp maps cache time back to source seconds for video retiming") {
    const std::vector<AudioWarpMarker> markers{{0.0, 0.0}, {96000.0, 2.0}};
    // 2 beats @120 BPM = 1 s cache: cache time t maps to source 2t seconds.
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 120.0, 0.0) == Catch::Approx(0.0));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 120.0, 0.25) == Catch::Approx(0.5));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 120.0, 0.5) == Catch::Approx(1.0));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 120.0, 1.0) == Catch::Approx(2.0));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 120.0, 1.5) == Catch::Approx(2.0));
    // Played window [0.5, 1.5] beats: half a second of cache from source 0.5 s to 1.5 s.
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.5, 1.5, 120.0, 0.0) == Catch::Approx(0.5));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.5, 1.5, 120.0, 0.5) == Catch::Approx(1.5));
    // At 60 BPM one cache second advances one beat -> 1 s of source here.
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 60.0, 0.5) == Catch::Approx(0.5));
    // Piecewise markers {0->beat0, 48000->beat1, 96000->beat4} @120 BPM.
    const std::vector<AudioWarpMarker> piecewise{{0.0, 0.0}, {48000.0, 1.0}, {96000.0, 4.0}};
    REQUIRE(audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, 0.25) == Catch::Approx(0.5));
    REQUIRE(audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, 0.5) == Catch::Approx(1.0));
    REQUIRE(audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, 1.0) ==
            Catch::Approx(64000.0 / 48000.0));
    REQUIRE(audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, 1.5) ==
            Catch::Approx(80000.0 / 48000.0));
    REQUIRE(audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, 2.0) == Catch::Approx(2.0));
    // Degenerate inputs fall back to the cache position.
    REQUIRE(audioWarpSourceSecondsAt({}, 0.0, 0.0, 120.0, 0.75) == Catch::Approx(0.75));
    REQUIRE(audioWarpSourceSecondsAt(markers, 0.0, 0.0, 0.0, 0.75) == Catch::Approx(0.75));

    // Inverse mapping (UI scrub source seconds -> engine cache timeline seconds).
    for (double cacheSeconds : {0.0, 0.25, 0.5, 0.75, 1.0, 1.5, 2.0}) {
        const double src = audioWarpSourceSecondsAt(piecewise, 0.0, 0.0, 120.0, cacheSeconds);
        REQUIRE(audioWarpCacheSecondsAtSource(piecewise, 0.0, 0.0, 120.0, src) ==
                Catch::Approx(cacheSeconds));
    }
    // Played window [0.5,1.5] beats at 120 BPM is 0.5 s of cache.
    REQUIRE(audioWarpCacheSecondsAtSource(markers, 0.5, 1.5, 120.0, 0.5) ==
            Catch::Approx(0.0));
    REQUIRE(audioWarpCacheSecondsAtSource(markers, 0.5, 1.5, 120.0, 1.5) ==
            Catch::Approx(0.5));
    REQUIRE(audioWarpCacheSecondsAtSource(markers, 0.5, 1.5, 120.0, 0.0) ==
            Catch::Approx(0.0)); // clamped before window start
    REQUIRE(audioWarpCacheSecondsAtSource(markers, 0.5, 1.5, 120.0, 9.0) ==
            Catch::Approx(0.5)); // clamped after window end

    // Only media/video clips with a valid warp map switch video to the native decoder.
    Clip clip;
    clip.source = json{{"id", "ffmpeg_source"}, {"type", "obs"}};
    REQUIRE_FALSE(clipVideoFollowsWarp(clip));
    ClipAudioEdit edit;
    REQUIRE(audioWarpInitFromRange(edit, 0.0, 96000.0, 48000.0, 120.0));
    clip.audio_edit = edit;
    REQUIRE(clipVideoFollowsWarp(clip));
    clip.source = json{{"id", "rona_media"}, {"type", "obs"}};
    REQUIRE(clipVideoFollowsWarp(clip));
    clip.source = json{{"id", "ffmpeg_source"}, {"type", "video"}};
    REQUIRE(clipVideoFollowsWarp(clip));
    clip.source = json{{"id", "image_source"}, {"type", "image"}};
    REQUIRE_FALSE(clipVideoFollowsWarp(clip));
    clip.source = json{{"id", "ffmpeg_source"}, {"type", "obs"}};
    clip.audio_edit.warp_enabled = false;
    REQUIRE_FALSE(clipVideoFollowsWarp(clip));
    clip.audio_edit.warp_enabled = true;
    clip.audio_edit.warp_markers = {{100.0, 0.0}};
    REQUIRE_FALSE(clipVideoFollowsWarp(clip));

    // Audio-only containers stay on the normal media source (audio still warps).
    clip.audio_edit = edit;
    clip.source = json{{"id", "ffmpeg_source"},
                       {"type", "obs"},
                       {"settings", {{"local_file", "track.WAV"}}}};
    REQUIRE(isAudioOnlyMediaFile("track.WAV"));
    REQUIRE(isAudioOnlyMediaFile("song.mp3"));
    REQUIRE_FALSE(isAudioOnlyMediaFile("clip.MP4"));
    REQUIRE_FALSE(clipVideoFollowsWarp(clip));
    clip.source["settings"]["local_file"] = "clip.mp4";
    REQUIRE(clipVideoFollowsWarp(clip));
}

namespace audio_edit_test {

std::vector<float> sineFrames(int frames, double hz, float amplitude = 0.5f,
                              int sampleRate = 48000) {
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    const double pi = 3.14159265358979323846;
    for (int i = 0; i < frames; ++i)
        out[static_cast<size_t>(i)] =
            static_cast<float>(amplitude * std::sin(2.0 * pi * hz * i / sampleRate));
    return out;
}

double toneFrequency(const std::vector<float>& mono, int begin, int end, int sampleRate = 48000) {
    begin = std::max(0, std::min(begin, static_cast<int>(mono.size())));
    end = std::max(begin, std::min(end, static_cast<int>(mono.size())));
    int crossings = 0;
    float previous = 0.0f;
    bool have = false;
    for (int i = begin; i < end; ++i) {
        const float v = mono[static_cast<size_t>(i)];
        if (v == 0.0f) continue;
        if (have && ((v > 0.0f) != (previous > 0.0f))) ++crossings;
        previous = v;
        have = true;
    }
    const double seconds = static_cast<double>(end - begin) / sampleRate;
    return seconds > 0.0 ? crossings / (2.0 * seconds) : 0.0;
}

} // namespace audio_edit_test

TEST_CASE("Warp cache renderer maps markers, windows and warp modes") {
    using namespace rona::media;
    const double pi = 3.14159265358979323846;

    // 1 s 440 Hz source mapped onto 2 beats @120 BPM = 1 s output: speed 1.
    auto tone = std::make_shared<audio_edit_test::StereoPcm>(
        audio_edit_test::sineFrames(48000, 440.0));
    WarpRenderParams params;
    params.path = "tone.wav";
    params.markers = {{0.0, 0.0}, {48000.0, 2.0}};
    params.bpm = 120.0;
    params.outputSampleRate = 48000;
    REQUIRE(warpParamsValid(params));
    REQUIRE(warpPlayEndEffective(params) == Catch::Approx(2.0));

    std::string error;
    auto cache = renderWarpCache(tone, params, &error);
    REQUIRE(cache != nullptr);
    REQUIRE(cache->sampleRate() == 48000);
    REQUIRE(cache->frames() == 48000);
    REQUIRE(cache->seconds() == Catch::Approx(1.0));
    const double freqOne = audio_edit_test::toneFrequency(cache->left(), 8000, 40000);
    REQUIRE(freqOne == Catch::Approx(440.0).margin(15.0));
    double energy = 0.0;
    for (int i = 8000; i < 40000; ++i) energy += cache->left()[static_cast<size_t>(i)] *
                                                        cache->left()[static_cast<size_t>(i)];
    const double rms = std::sqrt(energy / 32000.0);
    REQUIRE(rms == Catch::Approx(0.5 / std::sqrt(2.0)).margin(0.08));
    // Stereo reader: both channels match, out-of-range reads silence.
    REQUIRE(cache->right()[20000] == Catch::Approx(cache->left()[20000]));
    std::vector<float> edge(8, 1.0f);
    cache->read(0, -4, 8, edge.data());
    REQUIRE(edge[0] == 0.0f);
    REQUIRE(edge[3] == 0.0f);
    REQUIRE(edge[4] == Catch::Approx(cache->left()[0]));

    // Half speed: 1 s source over 4 beats @120 = 2 s output.
    WarpRenderParams slow = params;
    slow.markers = {{0.0, 0.0}, {48000.0, 4.0}};
    auto stretched = renderWarpCache(tone, slow, &error);
    REQUIRE(stretched != nullptr);
    REQUIRE(stretched->frames() == 96000);
    REQUIRE(audio_edit_test::toneFrequency(stretched->left(), 16000, 80000) ==
            Catch::Approx(440.0).margin(20.0));

    // Re-pitch: pitch rides speed (half speed -> ~220 Hz).
    WarpRenderParams repitch = slow;
    repitch.mode = "re-pitch";
    auto varispeed = renderWarpCache(tone, repitch, &error);
    REQUIRE(varispeed != nullptr);
    REQUIRE(varispeed->frames() == 96000);
    const double freqVar = audio_edit_test::toneFrequency(varispeed->left(), 16000, 80000);
    REQUIRE(freqVar == Catch::Approx(220.0).margin(15.0));

    // Played window [1, 3) beats on a 2 s source (440 Hz then 880 Hz).
    std::vector<float> twoTones = audio_edit_test::sineFrames(48000, 440.0);
    const auto second = audio_edit_test::sineFrames(48000, 880.0);
    twoTones.insert(twoTones.end(), second.begin(), second.end());
    auto source2s = std::make_shared<audio_edit_test::StereoPcm>(std::move(twoTones));
    WarpRenderParams window;
    window.path = "two.wav";
    window.markers = {{0.0, 0.0}, {96000.0, 4.0}};
    window.bpm = 120.0;
    window.playStart = 1.0;
    window.playEnd = 3.0;
    auto trimmed = renderWarpCache(source2s, window, &error);
    REQUIRE(trimmed != nullptr);
    REQUIRE(trimmed->frames() == 48000); // 2 beats @120 = 1 s
    REQUIRE(audio_edit_test::toneFrequency(trimmed->left(), 6000, 20000) ==
            Catch::Approx(440.0).margin(20.0));
    REQUIRE(audio_edit_test::toneFrequency(trimmed->left(), 28000, 42000) ==
            Catch::Approx(880.0).margin(30.0));

    // Marker segments with different stretch ratios: a burst at source frame 48000
    // anchored to beat 1 lands at output 0.5 s when it spans 2 beats originally.
    std::vector<float> burstFrames(96000, 0.0f);
    for (int i = 0; i < 960; ++i) {
        const double env = std::exp(-static_cast<double>(i) / 240.0);
        burstFrames[static_cast<size_t>(48000 + i)] =
            static_cast<float>(0.9 * std::sin(2.0 * pi * 1000.0 * i / 48000.0) * env);
    }
    auto sourceBurst = std::make_shared<audio_edit_test::StereoPcm>(burstFrames);
    WarpRenderParams piecewise;
    piecewise.path = "burst.wav";
    piecewise.markers = {{0.0, 0.0}, {48000.0, 1.0}, {96000.0, 4.0}};
    piecewise.bpm = 120.0;
    auto warped = renderWarpCache(sourceBurst, piecewise, &error);
    REQUIRE(warped != nullptr);
    REQUIRE(warped->frames() == 96000); // 4 beats @120 = 2 s
    auto peakBetween = [&](int begin, int end) {
        float peak = 0.0f;
        for (int i = std::max(0, begin); i < std::min(end, static_cast<int>(warped->frames())); ++i)
            peak = std::max(peak, std::fabs(warped->left()[static_cast<size_t>(i)]));
        return peak;
    };
    REQUIRE(peakBetween(0, 12000) < 0.05f);
    REQUIRE(peakBetween(24000 - 3600, 24000 + 7200) > 0.15f);
    REQUIRE(peakBetween(48000, 90000) < 0.05f);
    bool allFinite = true;
    for (float sample : warped->left()) allFinite = allFinite && std::isfinite(sample);
    REQUIRE(allFinite);

    // Cache identity is stable and sensitive to every render input.
    REQUIRE(warpCacheKey(params) == warpCacheKey(params));
    WarpRenderParams other = params;
    other.bpm = 121.0;
    REQUIRE(warpCacheKey(params) != warpCacheKey(other));
    other = params;
    other.mode = "re-pitch";
    REQUIRE(warpCacheKey(params) != warpCacheKey(other));
    other = params;
    other.markers[1].beat = 2.5;
    REQUIRE(warpCacheKey(params) != warpCacheKey(other));
    other = params;
    other.playStart = 0.25;
    REQUIRE(warpCacheKey(params) != warpCacheKey(other));

    // Degenerate inputs are rejected with a message.
    WarpRenderParams bad = params;
    bad.bpm = 0.0;
    error.clear();
    REQUIRE(renderWarpCache(tone, bad, &error) == nullptr);
    REQUIRE_FALSE(error.empty());
    bad = params;
    bad.markers = {{0.0, 0.0}, {48000.0, 0.0}};
    error.clear();
    REQUIRE(renderWarpCache(tone, bad, &error) == nullptr);
    REQUIRE_FALSE(error.empty());
    REQUIRE(renderWarpCache(nullptr, params, nullptr) == nullptr);
}

TEST_CASE("Remove Background effect spec, presets, and A/V round-trip") {
    const EffectSpec* spec = findEffectSpec("remove_bg");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->label == "Remove Background");
    REQUIRE(spec->category == "Key");
    REQUIRE(spec->params.size() <= 8);

    Effect autoBg = makeEffect(*spec, "auto_backdrop");
    REQUIRE(autoBg.params.at("auto").value == Catch::Approx(1.0f));
    REQUIRE(autoBg.params.at("tolerance").value == Catch::Approx(0.30f));
    REQUIRE(autoBg.params.at("shadow").value == Catch::Approx(0.0f));

    Effect green = makeEffect(*spec, "green_screen");
    REQUIRE(green.params.at("auto").value == Catch::Approx(0.0f));
    REQUIRE(green.params.at("hue").value == Catch::Approx(120.0f));
    REQUIRE(green.params.at("spill").value == Catch::Approx(0.75f));

    Effect dark = makeEffect(*spec, "dark_studio");
    REQUIRE(dark.params.at("shadow").value == Catch::Approx(0.08f));

    Clip clip;
    clip.effects = {green, dark};
    const json encoded = clip;
    const Clip restored = encoded.get<Clip>();
    REQUIRE(restored.effects.size() == 2);
    REQUIRE(restored.effects[0].kind == "remove_bg");
    REQUIRE(restored.effects[0].params.at("hue").value == Catch::Approx(120.0f));
    REQUIRE(restored.effects[1].params.at("shadow").value == Catch::Approx(0.08f));

    ModContext ctx;
    const auto evaluated = evaluateEffectChain(restored.effects, ctx);
    REQUIRE(evaluated.size() == 2);
    REQUIRE(evaluated[0].params.at("spill").value == Catch::Approx(0.75f));
}

TEST_CASE("global transport pause propagates to mix, program and preview views") {
    Composition comp = Composition::create_default();
    rona::render::MixState state;
    state.comp = &comp;
    REQUIRE_FALSE(rona::render::takeView(state).transport_paused);
    REQUIRE_FALSE(rona::render::takePreview(state).transport_paused);

    state.transportPaused = true;
    // Pausing the transport is a runtime flag: it must not rewrite clip direction.
    REQUIRE(rona::render::takeView(state).transport_paused);
    REQUIRE(rona::render::takePreview(state).transport_paused);
    rona::render::takeProgram(state);
    REQUIRE(rona::render::takeProgramView(state).transport_paused);

    state.transportPaused = false;
    REQUIRE_FALSE(rona::render::takeView(state).transport_paused);
    REQUIRE_FALSE(rona::render::takeProgramView(state).transport_paused);
    REQUIRE_FALSE(rona::render::takePreview(state).transport_paused);
}

TEST_CASE("bypassed nodes rewire pass-through and mute generators") {
    auto makeNode = [](uint32_t id, const std::string& type) {
        NodeGraphNode node;
        node.id = id;
        node.type = type;
        return node;
    };
    NodeGraph graph;
    graph.nodes = {makeNode(1, "pattern"), makeNode(2, "transform"), makeNode(3, "output")};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}, NodeGraphCable{2, "out", 3, "in"}};
    CompiledGraph compiled;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.bypassed.size() == 3);
    REQUIRE(compiled.inputs[2]["in"] == 1);

    // Bypassed effect/transform passes its upstream Texture straight through to Output.
    graph.nodes[1].data = json::object();
    graph.nodes[1].data["bypass"] = true;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.bypassed[1] == 1);
    REQUIRE(compiled.inputs[2]["in"] == 0);

    // Bypassed generator has no matching Texture input, so the downstream input is muted.
    graph.nodes[0].data = json::object();
    graph.nodes[0].data["bypass"] = true;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.bypassed[0] == 1);
    REQUIRE(compiled.inputs[2].find("in") == compiled.inputs[2].end());

    // A bypassed Output is flagged; the renderer turns that into an empty frame.
    graph.nodes[0].data["bypass"] = false;
    graph.nodes[1].data["bypass"] = false;
    graph.nodes[2].data = json::object();
    graph.nodes[2].data["bypass"] = true;
    REQUIRE(compileNodeGraph(graph, compiled));
    REQUIRE(compiled.bypassed[2] == 1);
    REQUIRE(compiled.inputs[2]["in"] == 1);
}

TEST_CASE("Audio edit sample trim and warped played window stay unified") {
    ClipAudioEdit edit;
    edit.source_sample_rate = 48000.0;
    edit.source_frames = 480000; // 10 s
    edit.source_offset_frames = 48000; // 1 s
    edit.source_length_frames = 240000; // 5 s -> [1, 6)
    edit.warp_enabled = true;
    edit.warp_bpm = 120.0;
    edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
    edit.warp_beats = 8.0;

    REQUIRE(audioWarpSyncWindowToTrim(edit));
    REQUIRE(edit.warp_play_start == Catch::Approx(0.8));
    REQUIRE(edit.warp_play_end == Catch::Approx(4.8));
    REQUIRE(audioWarpPlayLen(edit) == Catch::Approx(4.0));

    // Editing the warp played window reflects back into the sample trim frames.
    edit.warp_play_start = 2.0;
    edit.warp_play_end = 4.0;
    REQUIRE(audioWarpSyncTrimToWindow(edit));
    REQUIRE(edit.source_offset_frames == Catch::Approx(120000.0).margin(1.0));
    REQUIRE(edit.source_length_frames == 120000);
    REQUIRE(edit.clip_length_beats == Catch::Approx(2.0));

    // Non-linear marker maps: trim -> beats and beats -> trim stay exact inverses.
    edit.warp_markers = {{0.0, 0.0}, {240000.0, 1.0}, {480000.0, 4.0}};
    edit.source_offset_frames = 120000.0;
    edit.source_length_frames = 240000;
    REQUIRE(audioWarpSyncWindowToTrim(edit));
    REQUIRE(edit.warp_play_start == Catch::Approx(0.5));
    REQUIRE(edit.warp_play_end == Catch::Approx(2.5));
    REQUIRE(audioWarpPlayLen(edit) == Catch::Approx(2.0));

    // Whole-source trim stores the whole-window sentinel (0).
    edit.source_offset_frames = 0.0;
    edit.source_length_frames = 480000;
    REQUIRE(audioWarpSyncWindowToTrim(edit));
    REQUIRE(edit.warp_play_start == Catch::Approx(0.0));
    REQUIRE(edit.warp_play_end == Catch::Approx(0.0));

    // JSON keeps stored values for backward compatibility; the runtime sync helper aligns
    // any legacy mismatch to the sample trim without mutating the archive on load.
    edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
    edit.source_offset_frames = 60000.0;
    edit.source_length_frames = 300000;
    edit.warp_play_start = 3.0;
    edit.warp_play_end = 7.0;
    const json encoded = edit;
    ClipAudioEdit decoded = encoded.get<ClipAudioEdit>();
    REQUIRE(decoded.warp_play_start == Catch::Approx(3.0));
    REQUIRE(audioWarpSyncWindowToTrim(decoded));
    REQUIRE(decoded.warp_play_start == Catch::Approx(1.0));
    REQUIRE(decoded.warp_play_end == Catch::Approx(6.0));
}

TEST_CASE("Warp loop cycles snap to whole beats and force BPM transport") {
    using json = nlohmann::json;
    Clip clip;
    clip.media_secs = 8.0;
    clip.transport_mode = 0; // legacy Timeline project
    clip.bpm_multiplier = 0.5f;
    clip.audio_edit.source_sample_rate = 48000.0;
    clip.audio_edit.source_frames = 480000;
    clip.audio_edit.warp_enabled = true;
    clip.audio_edit.warp_bpm = 120.0;
    clip.audio_edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
    normalizeClipAudioEdit(clip.audio_edit);

    // Warp valid: clock is forced to BPM with native multiplier 1.
    REQUIRE(applyWarpTransportRule(clip));
    REQUIRE(clip.transport_mode == 1);
    REQUIRE(clip.bpm_multiplier == Catch::Approx(1.0f));
    REQUIRE_FALSE(applyWarpTransportRule(clip));

    // 1 bar = 4 beats from start 0.
    REQUIRE(applyWarpLoopToClip(clip, 4.0));
    REQUIRE(clip.audio_edit.warp_loop_beats == Catch::Approx(4.0));
    REQUIRE(clip.audio_edit.warp_play_start == Catch::Approx(0.0));
    REQUIRE(clip.audio_edit.warp_play_end == Catch::Approx(4.0));
    REQUIRE(audioWarpPlayLen(clip.audio_edit) == Catch::Approx(4.0));
    REQUIRE(clip.audio_edit.source_offset_frames == Catch::Approx(0.0));
    REQUIRE(clip.audio_edit.source_length_frames == 240000);
    REQUIRE(clip.out_point == Catch::Approx(5.0f));

    // 2 bars = 8 beats.
    REQUIRE(applyWarpLoopToClip(clip, 8.0));
    REQUIRE(audioWarpPlayLen(clip.audio_edit) == Catch::Approx(8.0));
    REQUIRE(clip.audio_edit.source_length_frames == 480000);
    REQUIRE(clip.out_point < 0.0f); // full file -> untrimmed sentinel

    // 1/2 bar and 1/4 bar.
    REQUIRE(applyWarpLoopToClip(clip, 2.0));
    REQUIRE(audioWarpPlayLen(clip.audio_edit) == Catch::Approx(2.0));
    REQUIRE(applyWarpLoopToClip(clip, 1.0));
    REQUIRE(audioWarpPlayLen(clip.audio_edit) == Catch::Approx(1.0));

    // Whole warp resets the sentinel and start/en.
    REQUIRE(applyWarpLoopToClip(clip, 0.0));
    REQUIRE(clip.audio_edit.warp_loop_beats == Catch::Approx(0.0));
    REQUIRE(clip.audio_edit.warp_play_start == Catch::Approx(0.0));
    REQUIRE(clip.audio_edit.warp_play_end == Catch::Approx(0.0));
    REQUIRE(audioWarpPlayLen(clip.audio_edit) == Catch::Approx(8.0));

    // Requesting more bars than remain clamps to whole beats still available.
    clip.audio_edit.warp_play_start = 6.0;
    REQUIRE(applyWarpLoopToClip(clip, 16.0));
    REQUIRE(clip.audio_edit.warp_loop_beats == Catch::Approx(2.0));
    REQUIRE(clip.audio_edit.warp_play_end == Catch::Approx(8.0));

    // Non-integer start snaps to the nearest whole beat; odd room clamps to whole beats.
    clip.audio_edit.warp_play_start = 1.37;
    clip.audio_edit.warp_loop_beats = 0.0;
    clip.audio_edit.warp_play_end = 0.0;
    REQUIRE(applyWarpLoopToClip(clip, 4.0));
    REQUIRE(clip.audio_edit.warp_play_start == Catch::Approx(1.0));
    REQUIRE(clip.audio_edit.warp_loop_beats == Catch::Approx(4.0));
    REQUIRE(clip.audio_edit.warp_play_end == Catch::Approx(5.0));

    // Fractional marker totals: only whole beats are looped.
    clip.audio_edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.4}};
    clip.audio_edit.warp_play_start = 0.0;
    clip.audio_edit.warp_loop_beats = 0.0;
    clip.audio_edit.warp_play_end = 0.0;
    normalizeClipAudioEdit(clip.audio_edit);
    REQUIRE(applyWarpLoopToClip(clip, 32.0));
    REQUIRE(clip.audio_edit.warp_loop_beats == Catch::Approx(8.0));
    REQUIRE(clip.audio_edit.warp_play_end == Catch::Approx(8.0));

    // Explicit beat window helper snaps both brackets.
    ClipAudioEdit edit;
    edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.4}};
    edit.warp_enabled = true;
    REQUIRE(audioWarpSetWindowBeats(edit, 1.4, 5.6));
    REQUIRE(edit.warp_loop_beats == Catch::Approx(5.0));
    REQUIRE(edit.warp_play_start == Catch::Approx(1.0));
    REQUIRE(edit.warp_play_end == Catch::Approx(6.0));

    // JSON field is additive: old payloads without it decode to 0 (whole warp).
    ClipAudioEdit legacy;
    legacy.warp_markers = {{0.0, 0.0}, {48000.0, 4.0}};
    legacy.warp_play_start = 1.0;
    legacy.warp_play_end = 3.0;
    json encoded = legacy;
    REQUIRE(encoded.value("warp_loop_beats", -1.0) == Catch::Approx(0.0));
    encoded.erase("warp_loop_beats");
    ClipAudioEdit decoded = encoded.get<ClipAudioEdit>();
    REQUIRE(decoded.warp_loop_beats == Catch::Approx(0.0));
    REQUIRE(decoded.warp_play_start == Catch::Approx(1.0));
    REQUIRE(decoded.warp_play_end == Catch::Approx(3.0));

    // Explicit loop survives a JSON round-trip.
    edit.warp_loop_beats = 4.0;
    json encodedLoop = edit;
    REQUIRE(encodedLoop.value("warp_loop_beats", 0.0) == Catch::Approx(4.0));
    ClipAudioEdit decodedLoop = encodedLoop.get<ClipAudioEdit>();
    REQUIRE(decodedLoop.warp_loop_beats == Catch::Approx(4.0));
    REQUIRE(audioWarpPlayLen(decodedLoop) == Catch::Approx(4.0));
}

TEST_CASE("Warp loop window quantizes to whole beats and scales with clip tempo") {
    ClipAudioEdit edit;
    edit.warp_enabled = true;
    edit.warp_bpm = 120.0;
    edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
    edit.warp_play_start = 1.25;
    edit.warp_play_end = 5.25;
    edit.warp_loop_beats = 4.0;
    normalizeClipAudioEdit(edit);
    REQUIRE(audioWarpQuantizeLoopToBeats(edit));
    REQUIRE(edit.warp_play_start == Catch::Approx(1.0));
    REQUIRE(edit.warp_loop_beats == Catch::Approx(4.0));
    REQUIRE(edit.warp_play_end == Catch::Approx(5.0));

    // Clip tempo change scales markers/window but the loop stays on whole beats.
    REQUIRE(audioWarpSetBpm(edit, 60.0));
    REQUIRE(audioWarpQuantizeLoopToBeats(edit));
    REQUIRE(edit.warp_play_start == Catch::Approx(1.0));
    REQUIRE(edit.warp_loop_beats >= 1.0);
    REQUIRE(std::fabs(edit.warp_loop_beats - std::round(edit.warp_loop_beats)) < 1e-6);

    // Warp Auto snap may use fractional visible grid steps (e.g. 1/2 beat).
    ClipAudioEdit fine;
    fine.warp_enabled = true;
    fine.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
    normalizeClipAudioEdit(fine);
    REQUIRE(audioWarpSetWindowBeats(fine, 1.3, 4.6, 0.5));
    REQUIRE(fine.warp_play_start == Catch::Approx(1.5));
    REQUIRE(fine.warp_play_end == Catch::Approx(4.5));
    REQUIRE(fine.warp_loop_beats == Catch::Approx(3.0));
    fine.warp_play_start = 0.2;
    fine.warp_loop_beats = 2.2;
    fine.warp_play_end = 2.4;
    REQUIRE(audioWarpQuantizeLoopToBeats(fine, 0.5));
    REQUIRE(fine.warp_play_start == Catch::Approx(0.0));
    REQUIRE(fine.warp_loop_beats == Catch::Approx(2.0));
    REQUIRE(fine.warp_play_end == Catch::Approx(2.0));
}


TEST_CASE("container nested graph round-trips with bounds flags and recursive ids") {
    NodeGraph leaf;
    NodeGraphNode leafNode;
    leafNode.id = 40;
    leafNode.type = "solid";
    leafNode.params = json{{"color", "#FF00AA"}, {"alpha", 1.0f}};
    leaf.nodes.push_back(leafNode);

    NodeGraphNode nested;
    nested.id = 20;
    nested.type = "container";
    nested.x = 30.0f;
    nested.y = 40.0f;
    nested.width = 260.0f;
    nested.height = 170.0f;
    nested.data = json{{"graph", leaf.toJson()},
                       {"inputs", json::array()},
                       {"outputs", json::array()},
                       {"collapsed", false}};

    NodeGraph child;
    NodeGraphNode transform;
    transform.id = 10;
    transform.type = "transform";
    transform.x = 150.0f;
    transform.y = 80.0f;
    transform.params = defaultParams(*findNodeType("transform"));
    NodeGraphNode solid;
    solid.id = 11;
    solid.type = "solid";
    solid.params = json{{"color", "#112233"}, {"alpha", 1.0f}};
    child.nodes = {solid, transform, nested};
    child.cables = {NodeGraphCable{11, "out", 10, "in"}};
    child.view = NodeGraphView{12.0f, -8.0f, 1.25f};

    NodeGraph root;
    NodeGraphNode source;
    source.id = 1;
    source.type = "solid";
    source.x = 20.0f;
    source.y = 40.0f;
    source.params = json{{"color", "#80FFD2"}, {"alpha", 1.0f}};
    NodeGraphNode container;
    container.id = 3;
    container.type = "container";
    container.x = 180.0f;
    container.y = 90.0f;
    container.width = 420.0f;
    container.height = 260.0f;
    container.params = defaultParams(*findNodeType("container"));
    container.params["title"] = "Container_A";
    container.data = json{
        {"graph", child.toJson()},
        {"inputs", json::array({json{{"name", "in"}, {"type", "Texture"}, {"node", 10}, {"port", "in"}}})},
        {"outputs", json::array({json{{"name", "out"}, {"type", "Texture"}, {"node", 10}, {"port", "out"}}})},
        {"collapsed", true},
        {"bypass", false},
        {"view", true},
        {"lock", false}};
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    output.x = 640.0f;
    output.y = 120.0f;
    root.nodes = {source, container, output};
    root.cables = {NodeGraphCable{1, "out", 3, "in"}, NodeGraphCable{3, "out", 2, "in"}};

    const json encoded = root.toJson();
    std::string error = "unexpected";
    const NodeGraph decoded = NodeGraph::fromJson(encoded, &error);
    REQUIRE(error.empty());
    REQUIRE(decoded == root);

    const NodeGraphNode* decodedContainer = decoded.findNode(3);
    REQUIRE(decodedContainer != nullptr);
    REQUIRE(decodedContainer->type == "container");
    REQUIRE(decodedContainer->width == Catch::Approx(420.0f));
    REQUIRE(decodedContainer->height == Catch::Approx(260.0f));
    REQUIRE(decodedContainer->data.value("collapsed", false));
    REQUIRE(decodedContainer->data.value("view", false));
    REQUIRE_FALSE(decodedContainer->data.value("bypass", true));
    REQUIRE(decodedContainer->params.value("title", std::string()) == "Container_A");
    REQUIRE(nodeInputPorts(*decodedContainer).size() == 1);
    REQUIRE(nodeInputPorts(*decodedContainer)[0].name == "in");
    REQUIRE(nodeOutputPorts(*decodedContainer).size() == 1);
    REQUIRE(nodeOutputPorts(*decodedContainer)[0].name == "out");
    const auto bindings = containerPortBindings(*decodedContainer, false);
    REQUIRE(bindings.size() == 1);
    REQUIRE(bindings[0].node == 10);
    REQUIRE(bindings[0].port == "in");
    REQUIRE(bindings[0].type == NodePortType::Texture);

    // Recursive nextNodeId sees ids 40 (nested leaf) and 20 (nested container) as well.
    REQUIRE(decoded.nextNodeId() == 41);
}

TEST_CASE("container boundaries flatten into the compiled graph deterministically") {
    NodeGraph child;
    NodeGraphNode transform;
    transform.id = 10;
    transform.type = "transform";
    transform.params = defaultParams(*findNodeType("transform"));
    child.nodes.push_back(transform);

    NodeGraph root;
    NodeGraphNode source;
    source.id = 1;
    source.type = "solid";
    source.params = json{{"color", "#80FFD2"}};
    NodeGraphNode container;
    container.id = 3;
    container.type = "container";
    container.params = defaultParams(*findNodeType("container"));
    container.data = json{
        {"graph", child.toJson()},
        {"inputs", json::array({json{{"name", "in"}, {"type", "Texture"}, {"node", 10}, {"port", "in"}}})},
        {"outputs", json::array({json{{"name", "out"}, {"type", "Texture"}, {"node", 10}, {"port", "out"}}})}};
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    root.nodes = {source, container, output};
    root.cables = {NodeGraphCable{1, "out", 3, "in"}, NodeGraphCable{3, "out", 2, "in"}};

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(root, compiled, &error));
    REQUIRE(error.empty());
    REQUIRE(compiled.graph.nodes.size() == 3);
    REQUIRE(compiled.graph.findNode(3) == nullptr); // container is flattened away
    REQUIRE(compiled.graph.findNode(1) != nullptr);
    REQUIRE(compiled.graph.findNode(10) != nullptr); // child id is preserved
    REQUIRE(compiled.graph.findNode(2) != nullptr);
    REQUIRE(compiled.order.size() == 3);
    const size_t sourceIdx = compiled.index_by_id.at(1);
    const size_t transformIdx = compiled.index_by_id.at(10);
    const size_t outputIdx = compiled.index_by_id.at(2);
    REQUIRE(compiled.inputs.at(transformIdx).at("in") == sourceIdx);
    REQUIRE(compiled.inputs.at(outputIdx).at("in") == transformIdx);
    auto orderPos = [&](size_t idx) {
        for (size_t i = 0; i < compiled.order.size(); ++i)
            if (compiled.order[i] == idx) return i;
        return compiled.order.size();
    };
    REQUIRE(orderPos(sourceIdx) < orderPos(transformIdx));
    REQUIRE(orderPos(transformIdx) < orderPos(outputIdx));
}

TEST_CASE("container output pass-through bypass and invalid mapping behaviour") {
    // Internal Output node is a pass-through: container output mapped to it exports its input.
    NodeGraph child;
    NodeGraphNode solid;
    solid.id = 10;
    solid.type = "solid";
    NodeGraphNode innerOutput;
    innerOutput.id = 11;
    innerOutput.type = "output";
    child.nodes = {solid, innerOutput};
    child.cables = {NodeGraphCable{10, "out", 11, "in"}};

    NodeGraph root;
    NodeGraphNode container;
    container.id = 3;
    container.type = "container";
    container.params = defaultParams(*findNodeType("container"));
    container.data = json{
        {"graph", child.toJson()},
        {"outputs", json::array({json{{"name", "out"}, {"type", "Texture"}, {"node", 11}, {"port", "out"}}})}};
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    root.nodes = {container, output};
    root.cables = {NodeGraphCable{3, "out", 2, "in"}};

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(root, compiled, &error));
    REQUIRE(compiled.graph.nodes.size() == 2);
    REQUIRE(compiled.graph.findNode(11) == nullptr);
    REQUIRE(compiled.inputs.at(compiled.index_by_id.at(2)).at("in") == compiled.index_by_id.at(10));

    // Bypassed container passes a matching input straight through and skips its children.
    NodeGraph bypassRoot;
    NodeGraphNode source;
    source.id = 1;
    source.type = "solid";
    NodeGraphNode bypassContainer;
    bypassContainer.id = 3;
    bypassContainer.type = "container";
    bypassContainer.params = defaultParams(*findNodeType("container"));
    bypassContainer.data = json{
        {"bypass", true},
        {"graph", child.toJson()},
        {"inputs", json::array({json{{"name", "in"}, {"type", "Texture"}, {"node", 10}, {"port", "in"}}})},
        {"outputs", json::array({json{{"name", "out"}, {"type", "Texture"}, {"node", 10}, {"port", "out"}}})}};
    NodeGraphNode bypassOutput;
    bypassOutput.id = 2;
    bypassOutput.type = "output";
    bypassRoot.nodes = {source, bypassContainer, bypassOutput};
    bypassRoot.cables = {NodeGraphCable{1, "out", 3, "in"}, NodeGraphCable{3, "out", 2, "in"}};
    CompiledGraph bypassCompiled;
    REQUIRE(compileNodeGraph(bypassRoot, bypassCompiled, &error));
    REQUIRE(bypassCompiled.graph.nodes.size() == 2);
    REQUIRE(bypassCompiled.graph.findNode(10) == nullptr);
    REQUIRE(bypassCompiled.inputs.at(bypassCompiled.index_by_id.at(2)).at("in") ==
            bypassCompiled.index_by_id.at(1));

    // A wired but unmapped boundary is reported instead of silently disappearing.
    NodeGraph invalid = root;
    NodeGraphNode* invalidContainer = invalid.findNode(3);
    REQUIRE(invalidContainer != nullptr);
    invalidContainer->data["outputs"] =
        json::array({json{{"name", "out"}, {"type", "Texture"}, {"node", 0}, {"port", ""}}});
    CompiledGraph invalidCompiled;
    REQUIRE_FALSE(compileNodeGraph(invalid, invalidCompiled, &error));
    REQUIRE_FALSE(error.empty());

    // Duplicate ids across container levels are rejected.
    NodeGraph duplicateRoot;
    duplicateRoot.nodes.push_back(container);
    duplicateRoot.nodes.push_back(solid); // id 10 also exists inside the child graph
    CompiledGraph duplicateCompiled;
    REQUIRE_FALSE(compileNodeGraph(duplicateRoot, duplicateCompiled, &error));
    REQUIRE(error.find("duplicate") != std::string::npos);
}

TEST_CASE("container preview static detection follows nested child activity") {
    NodeGraphNode staticContainer;
    staticContainer.id = 3;
    staticContainer.type = "container";
    staticContainer.params = defaultParams(*findNodeType("container"));
    NodeGraph staticChild;
    NodeGraphNode solid;
    solid.id = 10;
    solid.type = "solid";
    staticChild.nodes.push_back(solid);
    staticContainer.data = json{{"graph", staticChild.toJson()}};
    NodeGraph graph;
    graph.nodes.push_back(staticContainer);
    REQUIRE(nodeGraphIsStatic(graph));

    NodeGraph dynamicChild;
    NodeGraphNode checker;
    checker.id = 11;
    checker.type = "checker";
    checker.params = defaultParams(*findNodeType("checker"));
    checker.params["speed"] = 2.0f;
    dynamicChild.nodes.push_back(checker);
    staticContainer.data["graph"] = dynamicChild.toJson();
    graph.nodes = {staticContainer};
    REQUIRE_FALSE(nodeGraphIsStatic(graph));
}

namespace {

std::string readZipEntryTextForTest(const std::filesystem::path& archive,
                                    const char* entryName) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, archive.string().c_str(), 0)) return {};
    const int index = mz_zip_reader_locate_file(&zip, entryName, nullptr, 0);
    if (index < 0) {
        mz_zip_reader_end(&zip);
        return {};
    }
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(index), &size, 0);
    std::string out;
    if (data) {
        out.assign(static_cast<const char*>(data), size);
        mz_free(data);
    }
    mz_zip_reader_end(&zip);
    return out;
}

void writeZipForTest(const std::filesystem::path& archive,
                     const std::vector<std::pair<std::string, std::string>>& entries) {
    mz_zip_archive zip{};
    REQUIRE(mz_zip_writer_init_file(&zip, archive.string().c_str(), 0));
    for (const auto& [name, data] : entries)
        REQUIRE(mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(),
                                      MZ_NO_COMPRESSION));
    REQUIRE(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
}

} // namespace

TEST_CASE("autoPack never fails the save when a referenced media file is missing") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-missing-pack-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path offline = dir / "offline.mov";

    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 1;
    clip.name = "Offline";
    clip.source = json{{"type", "obs"},
                       {"id", "ffmpeg_source"},
                       {"settings", {{"local_file", offline.string()}}}};
    comp.layers[0].clips[0] = clip;

    const fs::path project = dir / "missing.rona";
    ProjectSaveOptions packAll;
    packAll.autoPack = true;
    ProjectMediaInfo media;
    const auto saved = saveProject(project.string(), comp, nullptr, &packAll, nullptr, &media);
    REQUIRE(saved.ok);
    REQUIRE(media.resources.size() == 1);
    CHECK_FALSE(media.resources[0].packed);
    CHECK(media.resources[0].missing);
    CHECK(media.resources[0].packedEntry.empty());
    CHECK(media.resources[0].originalPath == offline.string());
    CHECK_FALSE(fs::exists(project.string() + ".tmp"));

    std::vector<ProjectArchiveEntry> entries;
    REQUIRE(listProjectArchive(project.string(), entries));
    for (const ProjectArchiveEntry& entry : entries)
        CHECK(entry.name.rfind("visuals/media/", 0) != 0);

    Composition loaded;
    ProjectMediaInfo loadedMedia;
    REQUIRE(loadProject(project.string(), loaded, nullptr, &loadedMedia).ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    CHECK(loaded.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>() ==
          offline.string());
    REQUIRE(loadedMedia.resources.size() == 1);
    CHECK_FALSE(loadedMedia.resources[0].packed);
    CHECK(loadedMedia.resources[0].missing);

    fs::remove_all(dir, ec);
}

TEST_CASE("saveProject packs project-relative packPaths and resolves backslash paths") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-relative-pack-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "media", ec);
    const fs::path media = dir / "media" / "clip.bin";
    {
        std::ofstream out(media, std::ios::binary);
        out << std::string(321, 'C');
    }

    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 1;
    clip.name = "Relative";
    clip.source = json{{"type", "obs"},
                       {"id", "ffmpeg_source"},
                       {"settings", {{"local_file", media.string()}}}};
    comp.layers[0].clips[0] = clip;

    const fs::path project = dir / "packed-by-relative.rona";
    ProjectSaveOptions selected;
    selected.packPaths.push_back("media/clip.bin"); // project-relative, not CWD-relative
    ProjectMediaInfo mediaOut;
    REQUIRE(saveProject(project.string(), comp, nullptr, &selected, nullptr, &mediaOut).ok);
    REQUIRE(mediaOut.resources.size() == 1);
    CHECK(mediaOut.resources[0].packed);

    Composition unpackedBack;
    ProjectMediaInfo loadedMedia;
    REQUIRE(loadProject(project.string(), unpackedBack, nullptr, &loadedMedia).ok);
    REQUIRE(loadedMedia.resources.size() == 1);
    CHECK(loadedMedia.resources[0].packed);
    const std::string extracted =
        unpackedBack.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>();
    CHECK(fs::file_size(extracted) == 321);

    // A relative media path recorded with Windows separators resolves against the
    // project directory on every platform.
    const fs::path backslashProject = dir / "backslash.rona";
    comp.layers[0].clips[0]->source["settings"]["local_file"] = "media\\clip.bin";
    ProjectMediaInfo refMedia;
    REQUIRE(saveProject(backslashProject.string(), comp, nullptr, nullptr, nullptr, &refMedia).ok);
    REQUIRE(refMedia.resources.size() == 1);
    CHECK_FALSE(refMedia.resources[0].missing);
    CHECK(refMedia.resources[0].originalPath == "media\\clip.bin");
    Composition reloaded;
    REQUIRE(loadProject(backslashProject.string(), reloaded).ok);
    CHECK(reloaded.layers[0].clips[0]->source.at("settings").at("local_file").get<std::string>() ==
          media.lexically_normal().string());

    fs::remove_all(dir, ec);
}

TEST_CASE("loadProject ignores zip-slip media entries outside the cache folder") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-zipslip-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path cache = dir / "cache";
    const fs::path archive = dir / "evil.rona";
    const fs::path escapedRel = cache / "Projects" / "escaped.bin";
    const fs::path escapedAbs = dir / "abs-escaped.bin";
    fs::remove(escapedRel, ec);
    fs::remove(escapedAbs, ec);

    Composition base = Composition::create_default();
    nlohmann::json doc = base;
    const std::string absoluteEntry = "visuals/media/" + escapedAbs.generic_string();
    writeZipForTest(archive,
                    {{".package/manifest.json", R"({"formatVersion":2,"mediaMode":"packed"})"},
                     {"visuals/composition.json", doc.dump()},
                     {"visuals/media/../escaped.bin", "ESCAPED"},
                     {absoluteEntry, "ESCAPED-ABS"},
                     {"visuals/media/safe.bin", "SAFE"}});

#if defined(_WIN32)
    _putenv_s("RONA_CACHE_DIR", cache.string().c_str());
#else
    setenv("RONA_CACHE_DIR", cache.string().c_str(), 1);
#endif
    Composition loaded;
    ProjectMediaInfo media;
    const auto result = loadProject(archive.string(), loaded, nullptr, &media);
#if defined(_WIN32)
    _putenv_s("RONA_CACHE_DIR", "");
#else
    unsetenv("RONA_CACHE_DIR");
#endif
    REQUIRE(result.ok);
    CHECK_FALSE(fs::exists(escapedRel));
    CHECK_FALSE(fs::exists(escapedAbs));
    REQUIRE(media.resources.size() == 1);
    CHECK(fs::exists(media.resources[0].resolvedPath));
    CHECK(fs::file_size(media.resources[0].resolvedPath) == 4);

    fs::remove_all(dir, ec);
}

TEST_CASE("packed browser pages store a relative URL and survive re-save") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-html-relative-url-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "site", ec);
    {
        std::ofstream page(dir / "site" / "page.html", std::ios::binary);
        page << "<html><body style=\"background:url('bg.png')\">hi</body></html>";
        std::ofstream bg(dir / "site" / "bg.png", std::ios::binary);
        bg << "png";
    }
    std::string pageUrl = "file:///" + (dir / "site" / "page.html").generic_string();
#if defined(_WIN32)
    pageUrl.erase(7, 1);
#endif
    auto comp = Composition::create_default();
    Clip clip;
    clip.id = 9;
    clip.name = "Page";
    clip.source = json{{"type", "obs"},
                       {"id", "browser_source"},
                       {"settings", json{{"local_file", true}, {"url", pageUrl}}}};
    comp.layers[0].clips[0] = clip;

    const fs::path project = dir / "page.rona";
    ProjectSaveOptions pack;
    pack.autoPack = true;
    ProjectMediaInfo media;
    REQUIRE(saveProject(project.string(), comp, nullptr, &pack, nullptr, &media).ok);
    const std::string composition = readZipEntryTextForTest(project, "visuals/composition.json");
    REQUIRE_FALSE(composition.empty());
    CHECK(composition.find("\"url\": \"page/page.html\"") != std::string::npos);
    CHECK(composition.find("file:///page/page.html") == std::string::npos);

    Composition loaded;
    ProjectMediaInfo loadedMedia;
    REQUIRE(loadProject(project.string(), loaded, nullptr, &loadedMedia).ok);
    const std::string firstUrl =
        loaded.layers[0].clips[0]->source.at("settings").at("url").get<std::string>();
    REQUIRE(firstUrl.rfind("file:///", 0) == 0);
    const fs::path firstFile(firstUrl.substr(8));
    REQUIRE(fs::exists(firstFile));
    REQUIRE(fs::exists(firstFile.parent_path() / "bg.png"));

    // Saving the loaded project again keeps the packed page working.
    ProjectMediaInfo secondMedia;
    REQUIRE(saveProject(project.string(), loaded, nullptr, nullptr, &loadedMedia, &secondMedia).ok);
    Composition reloaded;
    REQUIRE(loadProject(project.string(), reloaded).ok);
    const std::string secondUrl =
        reloaded.layers[0].clips[0]->source.at("settings").at("url").get<std::string>();
    REQUIRE(secondUrl.rfind("file:///", 0) == 0);
    CHECK(fs::exists(fs::path(secondUrl.substr(8))));

    fs::remove_all(dir, ec);
}

TEST_CASE("loadProject tolerates malformed manifest resource metadata") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-bad-manifest-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path archive = dir / "bad-manifest.rona";
    Composition base = Composition::create_default();
    nlohmann::json doc = base;
    writeZipForTest(
        archive,
        {{".package/manifest.json",
          R"({"formatVersion":2,"mediaMode":7,"resources":[{"originalPath":42,"packedEntry":false,"packed":"yes","size":"abc"}]})"},
         {"visuals/composition.json", doc.dump()}});
    Composition loaded;
    ProjectMediaInfo media;
    ProjectResult result;
    REQUIRE_NOTHROW(result = loadProject(archive.string(), loaded, nullptr, &media));
    REQUIRE(result.ok);
    REQUIRE(media.resources.size() == 1);
    CHECK(media.mediaMode == "reference");
    CHECK(media.resources[0].originalPath.empty());
    CHECK(media.resources[0].packedEntry.empty());
    CHECK_FALSE(media.resources[0].packed);
    CHECK(media.resources[0].size == 0);
    CHECK(media.resources[0].missing);
    fs::remove_all(dir, ec);
}


TEST_CASE("applyClipFitMode resets box, manual transform and transform modulation bases") {
    using namespace rona::core;
    Clip clip;
    clip.resize_mode = 0; // Fill
    clip.width = 640;
    clip.height = 360;
    clip.scale_x = 150.0f;
    clip.scale_y = 175.0f;
    clip.pos_x = 25.0f;
    clip.pos_y = -10.0f;
    clip.anchor_x = 1.0f;
    clip.anchor_y = 1.0f;
    clip.source = json{{"id", "ffmpeg_source"},
                       {"type", "obs"},
                       {"settings", json{{"local_file", "/tmp/demo.mp4"}}}};
    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clip.clip_graph.has_value());
    syncClipGraphFromClip(clip);
    uint32_t xformId = 0;
    json xformParams = json::object();
    REQUIRE(clipTransformNodeParams(clip, xformId, xformParams));
    const std::string prefix = "param/" + std::to_string(xformId) + ":";

    ModConfig cfg;
    cfg.base = 150.0f;
    clip.modulation["transform/scale_x"] = cfg;
    cfg.base = 150.0f;
    clip.modulation[prefix + "scale_x"] = cfg;
    cfg.base = 175.0f;
    clip.modulation[prefix + "scale_y"] = cfg;
    cfg.base = 140.0f;
    clip.modulation[prefix + "scale"] = cfg;
    cfg.base = 25.0f;
    clip.modulation[prefix + "pos_x"] = cfg;
    cfg.base = -10.0f;
    clip.modulation[prefix + "pos_y"] = cfg;
    cfg.base = 1.0f;
    clip.modulation[prefix + "anchor_x"] = cfg;
    cfg.base = 1.0f;
    clip.modulation[prefix + "anchor_y"] = cfg;

    applyClipFitMode(clip, 1); // Fit
    CHECK(clip.resize_mode == 1);
    CHECK(clip.width == 0);
    CHECK(clip.height == 0);
    CHECK(clip.scale_x == Catch::Approx(100.0f));
    CHECK(clip.scale_y == Catch::Approx(100.0f));
    CHECK(clip.pos_x == Catch::Approx(0.0f));
    CHECK(clip.pos_y == Catch::Approx(0.0f));
    CHECK(clip.anchor_x == Catch::Approx(0.0f));
    CHECK(clip.anchor_y == Catch::Approx(0.0f));
    // Legacy transform modulation base and pinned Transform node param channels are reset
    // while the modulation assignments themselves stay attached.
    CHECK(clip.modulation.at("transform/scale_x").base == Catch::Approx(100.0f));
    CHECK(clip.modulation.at(prefix + "scale").base == Catch::Approx(100.0f));
    CHECK(clip.modulation.at(prefix + "scale_x").base == Catch::Approx(100.0f));
    CHECK(clip.modulation.at(prefix + "scale_y").base == Catch::Approx(100.0f));
    CHECK(clip.modulation.at(prefix + "pos_x").base == Catch::Approx(0.0f));
    CHECK(clip.modulation.at(prefix + "pos_y").base == Catch::Approx(0.0f));
    CHECK(clip.modulation.at(prefix + "anchor_x").base == Catch::Approx(0.0f));
    CHECK(clip.modulation.at(prefix + "anchor_y").base == Catch::Approx(0.0f));

    uint32_t xformIdAfter = 0;
    json paramsAfter = json::object();
    REQUIRE(clipTransformNodeParams(clip, xformIdAfter, paramsAfter));
    CHECK(xformIdAfter == xformId);
    CHECK(paramsAfter.value("scale", 0.0f) == Catch::Approx(100.0f));
    CHECK(paramsAfter.value("scale_x", 0.0f) == Catch::Approx(100.0f));
    CHECK(paramsAfter.value("scale_y", 0.0f) == Catch::Approx(100.0f));
    CHECK(paramsAfter.value("pos_x", 99.0f) == Catch::Approx(0.0f));
    CHECK(paramsAfter.value("pos_y", 99.0f) == Catch::Approx(0.0f));
    CHECK(paramsAfter.value("anchor_x", 99.0f) == Catch::Approx(0.0f));
    CHECK(paramsAfter.value("anchor_y", 99.0f) == Catch::Approx(0.0f));

    // The media.video lane receives the resize mode and cleared explicit box so the node
    // renderer honours Fill/Fit/Stretch/Original + Fit.
    const NodeGraphNode* video = nullptr;
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes)
        if (node.type == "media.video") video = &node;
    REQUIRE(video != nullptr);
    CHECK(video->params.value("resize_mode", -1) == 1);
    CHECK(video->params.value("box_width", -1) == 0);
    CHECK(video->params.value("box_height", -1) == 0);

    // Choosing Stretch (or any other mode) also clears a manual box/scale/offset.
    clip.width = 320;
    clip.scale_x = 80.0f;
    clip.pos_x = 10.0f;
    applyClipFitMode(clip, 2);
    CHECK(clip.resize_mode == 2);
    CHECK(clip.width == 0);
    CHECK(clip.scale_x == Catch::Approx(100.0f));
    CHECK(clip.pos_x == Catch::Approx(0.0f));
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes)
        if (node.type == "media.video") CHECK(node.params.value("resize_mode", -1) == 2);
}

TEST_CASE("applyClipFitMode works for legacy clips without a ClipGraph") {
    using namespace rona::core;
    Clip clip;
    clip.resize_mode = 0;
    clip.width = 400;
    clip.height = 0;
    clip.scale_y = 60.0f;
    clip.pos_y = 12.0f;
    ModConfig cfg;
    cfg.base = 60.0f;
    clip.modulation["transform/scale_y"] = cfg;
    cfg.base = 12.0f;
    clip.modulation["transform/pos_y"] = cfg;
    applyClipFitMode(clip, 1);
    CHECK(clip.resize_mode == 1);
    CHECK(clip.width == 0);
    CHECK(clip.height == 0);
    CHECK(clip.scale_y == Catch::Approx(100.0f));
    CHECK(clip.pos_y == Catch::Approx(0.0f));
    CHECK(clip.modulation.at("transform/scale_y").base == Catch::Approx(100.0f));
    CHECK(clip.modulation.at("transform/pos_y").base == Catch::Approx(0.0f));
}
