#include <catch_amalgamated.hpp>

#include <string>

#include "nodes/core/node_graph.h"
#include "rona/domain/model.h"

using namespace rona::core;

namespace {

Clip makeMediaClip() {
    Clip clip;
    clip.id = 77;
    clip.name = "Beat 001";
    clip.source = json{{"id", "ffmpeg_source"},
                       {"type", "obs"},
                       {"settings", json{{"local_file", "C:/media/Beat 001.mov"}}}};
    clip.speed = 1.25f;
    clip.bpm_multiplier = 0.75f;
    clip.play_mode = PlayMode::OnceClear;
    clip.direction = 1;
    clip.transport_mode = 1;
    clip.beat_loop = 2;
    clip.beats = 8.0f;
    clip.in_point = 0.5f;
    clip.out_point = 4.5f;
    clip.cue_point = 1.25f;
    clip.opacity = 0.8f;
    clip.volume_db = -3.0f;
    clip.sample_gain_db = 2.0f;
    clip.pan = 0.25f;
    clip.pitch = 0.9f;
    clip.stretch_mode = 2;
    clip.av_offset_ms = 12.0f;
    clip.media_secs = 10.0;
    clip.cue_points = {1.0f, 2.0f};
    clip.audio_edit.warp_enabled = true;
    clip.audio_edit.warp_markers = {AudioWarpMarker{0.0, 0.0}, AudioWarpMarker{48000.0, 2.0}};
    normalizeClipAudioEdit(clip.audio_edit);
    return clip;
}

} // namespace

TEST_CASE("ClipGraph conversion preserves legacy clip state and compiles") {
    Clip clip = makeMediaClip();
    REQUIRE(clipCanConvertToNode(clip));

    ClipGraph graph = clipGraphFromClip(clip);
    REQUIRE(graph.version == 1);
    REQUIRE(graph.kind == "media_clip");
    REQUIRE(graph.graph.nodes.size() == 2);
    const NodeGraphNode* media = clipGraphMediaNode(graph);
    REQUIRE(media != nullptr);
    REQUIRE(media->type == "media_clip");
    REQUIRE(graph.graph.findNode(2) != nullptr);
    REQUIRE(graph.graph.findNode(2)->type == "output");
    REQUIRE(graph.graph.cables.size() == 1);

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph.graph, compiled, &error));
    REQUIRE(compiled.order.size() == 2);

    // Legacy mirror stays untouched on conversion.
    REQUIRE(clip.in_point == Catch::Approx(0.5f));
    REQUIRE(clip.play_mode == PlayMode::OnceClear);
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/Beat 001.mov");

    // Every media field is mirrored into the wrapper node.
    REQUIRE(media->params.at("asset").get<std::string>() == "C:/media/Beat 001.mov");
    REQUIRE(media->params.at("speed").get<float>() == Catch::Approx(1.25f));
    REQUIRE(media->params.at("bpm_multiplier").get<float>() == Catch::Approx(0.75f));
    REQUIRE(media->params.at("play_mode").get<std::string>() == "once_clear");
    REQUIRE(media->params.at("direction").get<std::string>() == "reverse");
    REQUIRE(media->params.at("transport_mode").get<std::string>() == "bpm");
    REQUIRE(media->params.at("beat_loop").get<float>() == Catch::Approx(2.0f));
    REQUIRE(media->params.at("av_offset_ms").get<float>() == Catch::Approx(12.0f));
    REQUIRE(media->data.at("cue_points").size() == 2);
    REQUIRE(media->data.at("audio_edit").at("warp_enabled").get<bool>());
}

TEST_CASE("ClipGraph serialization is additive and keeps legacy project compatibility") {
    Clip legacy = makeMediaClip();
    json legacyJson = legacy;
    REQUIRE_FALSE(legacyJson.contains("clip_graph"));

    // Parsing an old clip without clip_graph leaves the node path disabled.
    Clip parsedLegacy = legacyJson.get<Clip>();
    REQUIRE_FALSE(parsedLegacy.clip_graph.has_value());
    REQUIRE(parsedLegacy.id == legacy.id);
    REQUIRE(parsedLegacy.source == legacy.source);

    // Converted clip persists graph additively; legacy fields remain readable by old builds.
    legacy.clip_graph = clipGraphFromClip(legacy);
    json convertedJson = legacy;
    REQUIRE(convertedJson.contains("clip_graph"));
    REQUIRE(convertedJson.contains("source"));
    REQUIRE(convertedJson.at("in_point").get<float>() == Catch::Approx(0.5f));

    Clip parsedConverted = convertedJson.get<Clip>();
    REQUIRE(parsedConverted.clip_graph.has_value());
    REQUIRE(parsedConverted.clip_graph->kind == "media_clip");
    REQUIRE(parsedConverted.clip_graph->graph.nodes.size() == 2);
    REQUIRE(parsedConverted.clip_graph->graph == legacy.clip_graph->graph);
    REQUIRE(parsedConverted.clip_graph->graph.findNode(2) != nullptr);
    REQUIRE(parsedConverted.clip_graph->graph.cables.size() == 1);
    REQUIRE(parsedConverted.in_point == Catch::Approx(0.5f));
    REQUIRE(parsedConverted.audio_edit == legacy.audio_edit);
}

TEST_CASE("ClipGraph node parameters and legacy mirror stay in sync") {
    Clip clip = makeMediaClip();
    clip.clip_graph = clipGraphFromClip(clip);

    // Edit the wrapper node the way the Node Editor does (graph -> clip mirror).
    NodeGraphNode* media =
        &clip.clip_graph->graph.nodes[0];
    REQUIRE(media->type == "media_clip");
    media->params["in_point"] = 1.0f;
    media->params["out_point"] = 3.0f;
    media->params["cue_point"] = 1.5f;
    media->params["speed"] = 1.5f;
    media->params["play_mode"] = "loop";
    media->params["direction"] = "forward";
    media->params["transport_mode"] = "timeline";
    media->params["stretch_mode"] = 1.0f;
    media->params["asset"] = "C:/media/Beat 002.wav";
    media->params["beats"] = 16.0f;
    media->data["cue_points"] = json::array({1.5, 2.5});

    REQUIRE(syncClipFromClipGraph(clip));
    REQUIRE(clip.in_point == Catch::Approx(1.0f));
    REQUIRE(clip.out_point == Catch::Approx(3.0f));
    REQUIRE(clip.cue_point == Catch::Approx(1.5f));
    REQUIRE(clip.speed == Catch::Approx(1.5f));
    REQUIRE(clip.play_mode == PlayMode::Loop);
    REQUIRE(clip.direction == 0);
    REQUIRE(clip.transport_mode == 0);
    REQUIRE(clip.stretch_mode == 1);
    REQUIRE(clip.beats == Catch::Approx(16.0f));
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/Beat 002.wav");
    REQUIRE(clip.cue_points == std::vector<float>{1.5f, 2.5f});
    // Sync is idempotent.
    REQUIRE_FALSE(syncClipFromClipGraph(clip));

    // Edit the legacy clip mirror the way the Clip Panel does (clip -> graph).
    clip.in_point = 2.0f;
    clip.out_point = 6.0f;
    clip.play_mode = PlayMode::Bounce;
    clip.source["settings"]["local_file"] = "C:/media/Beat 003.mp4";
    syncClipGraphFromClip(clip);
    media = &clip.clip_graph->graph.nodes[0];
    REQUIRE(media->params.at("in_point").get<float>() == Catch::Approx(2.0f));
    REQUIRE(media->params.at("out_point").get<float>() == Catch::Approx(6.0f));
    REQUIRE(media->params.at("play_mode").get<std::string>() == "bounce");
    REQUIRE(media->params.at("asset").get<std::string>() == "C:/media/Beat 003.mp4");
    REQUIRE(media->data.at("source").at("settings").at("local_file") ==
            "C:/media/Beat 003.mp4");
}

TEST_CASE("ClipGraph conversion is limited to media clips") {
    Clip nodes;
    nodes.source = json{{"id", "rona_nodes"}, {"type", "obs"}, {"settings", json::object()}};
    REQUIRE_FALSE(clipCanConvertToNode(nodes));

    Clip emptySource;
    REQUIRE_FALSE(clipCanConvertToNode(emptySource));

    Clip image;
    image.source = json{{"id", "image_source"},
                        {"settings", json{{"local_file", "C:/media/logo.png"}}}};
    REQUIRE_FALSE(clipCanConvertToNode(image));

    Clip audioOnly;
    audioOnly.source = json{{"id", "ffmpeg_source"},
                            {"settings", json{{"local_file", "C:/media/Beat 001.wav"}}}};
    REQUIRE(clipCanConvertToNode(audioOnly));
}
