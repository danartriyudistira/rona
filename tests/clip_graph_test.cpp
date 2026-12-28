#include <catch_amalgamated.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "nodes/core/node_graph.h"
#include "rona/domain/model.h"
#include "rona/project/project.h"
#include "syntetika/media/clip_runtime.h"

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

const NodeGraphNode* nodeOfType(const ClipGraph& graph, const char* type) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == type) return &node;
    return nullptr;
}

} // namespace

TEST_CASE("ClipGraph conversion produces a split AV graph and compiles") {
    Clip clip = makeMediaClip();
    REQUIRE(clipCanConvertToNode(clip));

    ClipGraph graph = clipGraphFromClip(clip);
    REQUIRE(graph.version == 2);
    REQUIRE(graph.kind == "media_graph");
    REQUIRE(graph.graph.nodes.size() == 3);
    const NodeGraphNode* video = clipGraphVideoNode(graph);
    const NodeGraphNode* audio = clipGraphAudioNode(graph);
    const NodeGraphNode* output = clipGraphOutputNode(graph);
    REQUIRE(video != nullptr);
    REQUIRE(audio != nullptr);
    REQUIRE(output != nullptr);
    REQUIRE(output->type == "clip_output");
    REQUIRE(graph.graph.cables.size() == 2);

    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph.graph, compiled, &error));
    REQUIRE(compiled.order.size() == 3);

    // Legacy mirror stays untouched on conversion.
    REQUIRE(clip.in_point == Catch::Approx(0.5f));
    REQUIRE(clip.play_mode == PlayMode::OnceClear);
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/Beat 001.mov");

    // Both lanes mirror the media state; initially they reference the same asset.
    REQUIRE(video->params.at("asset").get<std::string>() == "C:/media/Beat 001.mov");
    REQUIRE(audio->params.at("asset").get<std::string>() == "C:/media/Beat 001.mov");
    REQUIRE(video->params.at("speed").get<float>() == Catch::Approx(1.25f));
    REQUIRE(video->params.at("bpm_multiplier").get<float>() == Catch::Approx(0.75f));
    REQUIRE(video->params.at("play_mode").get<std::string>() == "once_clear");
    REQUIRE(video->params.at("direction").get<std::string>() == "reverse");
    REQUIRE(video->params.at("transport_mode").get<std::string>() == "bpm");
    REQUIRE(video->params.at("beat_loop").get<float>() == Catch::Approx(2.0f));
    REQUIRE(video->params.at("av_offset_ms").get<float>() == Catch::Approx(12.0f));
    REQUIRE(audio->params.at("volume_db").get<float>() == Catch::Approx(-3.0f));
    REQUIRE(audio->data.at("cue_points").size() == 2);
    REQUIRE(audio->data.at("audio_edit").at("warp_enabled").get<bool>());

    // Graph -> Media Core lanes: one video lane + one audio lane sharing the clip clock.
    std::vector<syntetika::media::MediaLaneConfig> lanes;
    REQUIRE(clipGraphToLanes(clip, 120.0f, lanes) == false); // clip not converted yet
    clip.clip_graph = graph;
    REQUIRE(clipHasSplitMediaGraph(clip));
    REQUIRE(clipGraphHasVideoLane(clip));
    REQUIRE(clipGraphHasAudioLane(clip));
    REQUIRE(clipGraphToLanes(clip, 120.0f, lanes));
    REQUIRE(lanes.size() == 2);
    REQUIRE(lanes[0].kind == syntetika::media::MediaLaneKind::Video);
    REQUIRE(lanes[0].asset.path == "C:/media/Beat 001.mov");
    REQUIRE(lanes[0].asset.hasVideo);
    REQUIRE(lanes[1].kind == syntetika::media::MediaLaneKind::Audio);
    REQUIRE(lanes[1].asset.path == "C:/media/Beat 001.mov");
    REQUIRE(lanes[1].asset.hasAudio);

    syntetika::media::ClipRuntime runtime;
    runtime.load(lanes, 120.0f);
    REQUIRE(runtime.hasVideo());
    REQUIRE(runtime.hasAudio());
    REQUIRE(runtime.laneCount() == 2);
}

TEST_CASE("ClipGraph audio-only conversion creates one audio lane feeding Clip Output") {
    Clip clip = makeMediaClip();
    clip.source = json{{"id", "ffmpeg_source"},
                       {"type", "obs"},
                       {"settings", json{{"local_file", "C:/media/Beat 001.wav"}}}};
    ClipGraph graph = clipGraphFromClip(clip);
    REQUIRE(graph.kind == "media_graph");
    REQUIRE(graph.graph.nodes.size() == 2);
    REQUIRE(clipGraphVideoNode(graph) == nullptr);
    REQUIRE(clipGraphAudioNode(graph) != nullptr);
    REQUIRE(graph.graph.cables.size() == 1);
    Clip converted = clip;
    converted.clip_graph = graph;
    REQUIRE_FALSE(clipGraphHasVideoLane(converted));
    REQUIRE(clipGraphHasAudioLane(converted));
    std::vector<syntetika::media::MediaLaneConfig> lanes;
    REQUIRE(clipGraphToLanes(converted, 120.0f, lanes));
    REQUIRE(lanes.size() == 1);
    REQUIRE(lanes[0].kind == syntetika::media::MediaLaneKind::Audio);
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
    REQUIRE(parsedConverted.clip_graph->kind == "media_graph");
    REQUIRE(parsedConverted.clip_graph->graph.nodes.size() == 3);
    REQUIRE(parsedConverted.clip_graph->graph == legacy.clip_graph->graph);
    REQUIRE(parsedConverted.in_point == Catch::Approx(0.5f));
    REQUIRE(parsedConverted.audio_edit == legacy.audio_edit);
}

TEST_CASE("Legacy media_clip wrapper graphs remain loadable") {
    Clip clip = makeMediaClip();
    ClipGraph wrapper;
    wrapper.version = 1;
    wrapper.kind = "media_clip";
    NodeGraphNode media;
    media.id = 1;
    media.type = "media_clip";
    if (const NodeTypeSpec* spec = findNodeType("media_clip"))
        media.params = defaultParams(*spec);
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    wrapper.graph.nodes = {media, output};
    wrapper.graph.cables.push_back(NodeGraphCable{1, "out", 2, "in"});
    clip.clip_graph = wrapper;

    const NodeGraphNode* node = clipGraphMediaNode(*clip.clip_graph);
    REQUIRE(node != nullptr);
    REQUIRE_FALSE(clipHasSplitMediaGraph(clip));
    REQUIRE_FALSE(clipGraphHasVideoLane(clip));

    // Graphic -> clip sync works for the old wrapper using clip fallbacks for missing params.
    clip.in_point = 0.5f;
    clip.out_point = 2.5f;
    clip.play_mode = PlayMode::Bounce;
    syncClipGraphFromClip(clip);
    node = clipGraphMediaNode(*clip.clip_graph);
    REQUIRE(node->params.at("asset").get<std::string>() == "C:/media/Beat 001.mov");
    REQUIRE(node->params.at("play_mode").get<std::string>() == "bounce");

    // Clip -> graph edit path.
    clip.clip_graph->graph.nodes[0].params["speed"] = 1.5f;
    clip.clip_graph->graph.nodes[0].params["play_mode"] = "loop";
    REQUIRE(syncClipFromClipGraph(clip));
    REQUIRE(clip.speed == Catch::Approx(1.5f));
    REQUIRE(clip.play_mode == PlayMode::Loop);
    REQUIRE_FALSE(syncClipFromClipGraph(clip));
}

TEST_CASE("ClipGraph node parameters and legacy mirror stay in sync") {
    Clip clip = makeMediaClip();
    clip.clip_graph = clipGraphFromClip(clip);

    // Edit the video wrapper node the way the Node Editor does (graph -> clip mirror).
    NodeGraphNode* video = &clip.clip_graph->graph.nodes[0];
    REQUIRE(video->type == "media.video");
    NodeGraphNode* audio = &clip.clip_graph->graph.nodes[1];
    REQUIRE(audio->type == "media.audio");
    video->params["in_point"] = 1.0f;
    video->params["out_point"] = 3.0f;
    video->params["cue_point"] = 1.5f;
    video->params["speed"] = 1.5f;
    video->params["play_mode"] = "loop";
    video->params["direction"] = "forward";
    video->params["transport_mode"] = "timeline";
    video->params["stretch_mode"] = 1.0f;
    video->params["asset"] = "C:/media/Beat 002.mp4";
    video->params["beats"] = 16.0f;
    video->data["cue_points"] = json::array({1.5, 2.5});
    // Replace the audio lane with a separate wav file.
    audio->params["asset"] = "C:/media/Beat 002.wav";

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
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/Beat 002.mp4");
    REQUIRE(clip.cue_points == std::vector<float>{1.5f, 2.5f});
    REQUIRE(clipGraphVideoFile(clip) == "C:/media/Beat 002.mp4");
    REQUIRE(clipGraphAudioFile(clip) == "C:/media/Beat 002.wav");
    REQUIRE(clipEngineVideoFile(clip) == "C:/media/Beat 002.mp4");
    REQUIRE(clipEngineHasVideoLane(clip));
    REQUIRE(clipPlaybackAudioFile(clip) == "C:/media/Beat 002.wav");
    REQUIRE(clipMuteNativeMediaAudio(clip));
    // Sync is idempotent.
    REQUIRE_FALSE(syncClipFromClipGraph(clip));

    // Edit the legacy clip mirror the way the Clip Panel does (clip -> graph). A distinct
    // audio asset must survive the video source changing; a shared asset follows it.
    clip.in_point = 2.0f;
    clip.out_point = 6.0f;
    clip.play_mode = PlayMode::Bounce;
    clip.source["settings"]["local_file"] = "C:/media/Beat 003.mp4";
    syncClipGraphFromClip(clip);
    video = &clip.clip_graph->graph.nodes[0];
    audio = &clip.clip_graph->graph.nodes[1];
    REQUIRE(video->params.at("in_point").get<float>() == Catch::Approx(2.0f));
    REQUIRE(video->params.at("out_point").get<float>() == Catch::Approx(6.0f));
    REQUIRE(video->params.at("play_mode").get<std::string>() == "bounce");
    REQUIRE(video->params.at("asset").get<std::string>() == "C:/media/Beat 003.mp4");
    REQUIRE(video->data.at("source").at("settings").at("local_file") ==
            "C:/media/Beat 003.mp4");
    REQUIRE(audio->params.at("asset").get<std::string>() == "C:/media/Beat 002.wav");

    // Audio node lane parameters are surfaced to the engine plan.
    audio->params["volume_db"] = -6.0f;
    audio->params["sample_gain_db"] = 1.5f;
    audio->params["pan"] = -0.35f;
    audio->params["pitch"] = 0.8f;
    audio->params["speed"] = 1.25f;
    audio->params["in_point"] = 0.75f;
    audio->params["out_point"] = 3.25f;
    audio->params["cue_point"] = 1.0f;
    audio->params["play_mode"] = "loop";
    audio->params["direction"] = "reverse";
    audio->params["transport_mode"] = "bpm";
    audio->params["offset_seconds"] = 0.5f;
    audio->params["av_offset_ms"] = -25.0f;
    syntetika::media::MediaLaneConfig lane;
    REQUIRE(clipGraphAudioLane(clip, 120.0f, lane));
    REQUIRE(lane.kind == syntetika::media::MediaLaneKind::Audio);
    REQUIRE(lane.asset.path == "C:/media/Beat 002.wav");
    REQUIRE(lane.volumeDb == Catch::Approx(-6.0f));
    REQUIRE(lane.sampleGainDb == Catch::Approx(1.5f));
    REQUIRE(lane.pan == Catch::Approx(-0.35f));
    REQUIRE(lane.policy.pitch == Catch::Approx(0.8f));
    REQUIRE(lane.policy.speed == Catch::Approx(1.25f));
    REQUIRE(lane.policy.in_point == Catch::Approx(0.75f));
    REQUIRE(lane.policy.out_point == Catch::Approx(3.25f));
    REQUIRE(lane.policy.cue_point == Catch::Approx(1.0f));
    REQUIRE(lane.policy.play_mode == syntetika::media::PlayMode::Loop);
    REQUIRE(lane.policy.direction == 1);
    REQUIRE(lane.policy.transport_mode == syntetika::media::kTransportBpm);
    REQUIRE(lane.offsetSeconds == Catch::Approx(0.5));
    REQUIRE(lane.avOffsetMs == Catch::Approx(-25.0f));
    REQUIRE(clipNeedsEngineAudio(clip));

    // Muted audio lane is excluded from the engine playback path.
    audio->params["muted"] = true;
    REQUIRE_FALSE(clipGraphHasAudioLane(clip));
    REQUIRE(clipPlaybackAudioFile(clip).empty());
    REQUIRE_FALSE(clipNeedsEngineAudio(clip));
    REQUIRE_FALSE(clipGraphAudioLane(clip, 120.0f, lane));
    REQUIRE(clipMuteNativeMediaAudio(clip));

    // Clip Panel mirror syncs must not reset the audio node's Mute edit from Node Editor.
    clip.opacity = 0.5f;
    syncClipGraphFromClip(clip);
    REQUIRE(audio->params.at("muted").get<bool>());
    REQUIRE(clipMuteNativeMediaAudio(clip));

    // Clearing the mute and sharing the video asset again makes the audio asset follow.
    audio->params["muted"] = false;
    audio->params["asset"] = video->params.at("asset").get<std::string>();
    clip.source["settings"]["local_file"] = "C:/media/Beat 004.mp4";
    syncClipGraphFromClip(clip);
    REQUIRE(audio->params.at("asset").get<std::string>() == "C:/media/Beat 004.mp4");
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

TEST_CASE("clipNeedsEngineAudio covers legacy media, split lanes and excludes non-media") {
    Clip legacyAudio;
    legacyAudio.source = json{{"id", "ffmpeg_source"},
                              {"settings", json{{"local_file", "C:/media/fresh.wav"}}}};
    REQUIRE(clipNeedsEngineAudio(legacyAudio));

    Clip legacyVideo;
    legacyVideo.source = json{{"id", "ffmpeg_source"},
                              {"settings", json{{"local_file", "C:/media/fresh.mp4"}}}};
    REQUIRE(clipNeedsEngineAudio(legacyVideo));

    Clip nodeSource;
    nodeSource.source = json{{"id", "rona_nodes"}, {"settings", json::object()}};
    REQUIRE_FALSE(clipNeedsEngineAudio(nodeSource));

    Clip image;
    image.source = json{{"id", "image_source"},
                        {"settings", json{{"local_file", "C:/media/logo.png"}}}};
    REQUIRE_FALSE(clipNeedsEngineAudio(image));

    // A video-only split graph (no media.audio node) must stay silent.
    Clip videoOnly = makeMediaClip();
    videoOnly.clip_graph = clipGraphFromClip(videoOnly);
    for (auto it = videoOnly.clip_graph->graph.nodes.begin();
         it != videoOnly.clip_graph->graph.nodes.end();) {
        if (it->type == "media.audio")
            it = videoOnly.clip_graph->graph.nodes.erase(it);
        else
            ++it;
    }
    REQUIRE_FALSE(clipNeedsEngineAudio(videoOnly));
}

TEST_CASE("ClipGraph lane edit commands add, replace, mute and remove media lanes") {
    Clip clip = makeMediaClip();
    clip.clip_graph = clipGraphFromClip(clip);
    REQUIRE(clipHasSplitMediaGraph(clip));

    // Replace the audio lane with a different wav asset; preserve video lane and drop
    // stale warp markers inherited from the original video/audio file.
    REQUIRE(clipGraphSetMediaAsset(clip, true, "C:/media/other.wav"));
    ClipAudioEdit laneEdit;
    REQUIRE(clipGraphAudioEdit(clip, laneEdit));
    REQUIRE_FALSE(audioWarpValid(laneEdit));
    syntetika::media::MediaLaneConfig laneAfterAsset;
    REQUIRE(clipGraphAudioLane(clip, 120.0f, laneAfterAsset));
    REQUIRE_FALSE(laneAfterAsset.policy.warp_valid);
    REQUIRE(laneAfterAsset.metadata.warpMarkers.empty());
    {
        // A warp map stored on the audio node itself is honoured for that lane.
        for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
            if (node.type != "media.audio") continue;
            ClipAudioEdit warped;
            warped.warp_enabled = true;
            warped.warp_markers = {AudioWarpMarker{0.0, 0.0}, AudioWarpMarker{48000.0, 2.0}};
            normalizeClipAudioEdit(warped);
            node.data["audio_edit"] = warped;
        }
        REQUIRE(clipGraphAudioEdit(clip, laneEdit));
        REQUIRE(audioWarpValid(laneEdit));
        REQUIRE(clipGraphAudioLane(clip, 120.0f, laneAfterAsset));
        REQUIRE(laneAfterAsset.policy.warp_valid);
        REQUIRE(laneAfterAsset.metadata.warpMarkers.size() == 2);
        // Replacing the audio asset again clears the old lane warp map.
        REQUIRE(clipGraphSetMediaAsset(clip, true, "C:/media/replaced.wav"));
        REQUIRE(clipGraphAudioEdit(clip, laneEdit));
        REQUIRE_FALSE(audioWarpValid(laneEdit));
        REQUIRE(clipGraphAudioLane(clip, 120.0f, laneAfterAsset));
        REQUIRE_FALSE(laneAfterAsset.policy.warp_valid);
        // Restore the wav used by the remaining assertions.
        REQUIRE(clipGraphSetMediaAsset(clip, true, "C:/media/other.wav"));
    }
    REQUIRE(clipGraphVideoFile(clip) == "C:/media/Beat 001.mov");
    REQUIRE(clipGraphAudioFile(clip) == "C:/media/other.wav");
    REQUIRE(clipPlaybackAudioFile(clip) == "C:/media/other.wav");
    REQUIRE(clipGraphHasAudioLane(clip));
    REQUIRE(clipNeedsEngineAudio(clip));
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/Beat 001.mov");

    // Mute toggles the audio node parameter without removing the lane.
    REQUIRE(clipGraphSetAudioMuted(clip, true));
    REQUIRE_FALSE(clipGraphHasAudioLane(clip));
    REQUIRE_FALSE(clipNeedsEngineAudio(clip));
    REQUIRE(clipGraphAudioFile(clip) == "C:/media/other.wav");
    REQUIRE(clipGraphSetAudioMuted(clip, false));
    REQUIRE(clipGraphHasAudioLane(clip));

    // Removing audio leaves video-only silent graph.
    REQUIRE(clipGraphRemoveMediaLane(clip, true));
    REQUIRE(clipGraphVideoNode(*clip.clip_graph) != nullptr);
    REQUIRE(clipGraphAudioNode(*clip.clip_graph) == nullptr);
    REQUIRE_FALSE(clipGraphHasAudioLane(clip));
    REQUIRE_FALSE(clipNeedsEngineAudio(clip));
    REQUIRE(clipGraphHasVideoLane(clip));

    // Adding audio back to a video-only graph creates and wires the lane.
    REQUIRE(clipGraphSetMediaAsset(clip, true, "C:/media/layer.wav"));
    REQUIRE(clipGraphAudioNode(*clip.clip_graph) != nullptr);
    REQUIRE(clipGraphHasAudioLane(clip));
    REQUIRE(clipGraphAudioFile(clip) == "C:/media/layer.wav");
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(clip.clip_graph->graph, compiled, &error));

    // The last remaining lane is protected from removal.
    REQUIRE(clipGraphRemoveMediaLane(clip, false)); // video removed, audio-only remains
    REQUIRE(clipGraphVideoNode(*clip.clip_graph) == nullptr);
    REQUIRE(clipGraphAudioNode(*clip.clip_graph) != nullptr);
    REQUIRE_FALSE(clipEngineHasVideoLane(clip));
    REQUIRE(clipEngineVideoFile(clip).empty());
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/layer.wav");
    REQUIRE_FALSE(clipGraphRemoveMediaLane(clip, true));

    // Audio-only graph can add a video lane; primary mirror follows video again.
    REQUIRE(clipGraphSetMediaAsset(clip, false, "C:/media/picture.mp4"));
    REQUIRE(clipGraphVideoNode(*clip.clip_graph) != nullptr);
    REQUIRE(clipGraphVideoFile(clip) == "C:/media/picture.mp4");
    REQUIRE(clip.source.at("settings").at("local_file") == "C:/media/picture.mp4");
    REQUIRE(clipGraphAudioFile(clip) == "C:/media/layer.wav");
}

TEST_CASE("Project packaging rewrites ClipGraph media assets and keeps legacy clips legacy") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-clipgraph-package-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const auto write = [](const fs::path& file) {
        std::ofstream out(file, std::ios::binary);
        out << "media-bytes";
    };
    write(dir / "video.mp4");
    write(dir / "audio.wav");
    write(dir / "legacy.mp4");

    auto comp = Composition::create_default();
    Clip converted = makeMediaClip();
    converted.id = 21;
    converted.source = json{{"id", "ffmpeg_source"},
                            {"type", "obs"},
                            {"settings", json{{"local_file", (dir / "video.mp4").generic_string()}}}};
    converted.clip_graph = clipGraphFromClip(converted);
    REQUIRE(clipGraphSetMediaAsset(converted, true, (dir / "audio.wav").generic_string()));
    comp.layers[0].clips[0] = converted;

    Clip legacy = makeMediaClip();
    legacy.id = 22;
    legacy.source = json{{"id", "ffmpeg_source"},
                         {"type", "obs"},
                         {"settings", json{{"local_file", (dir / "legacy.mp4").generic_string()}}}};
    comp.layers[0].clips[1] = legacy;

    const fs::path project = dir / "clipgraph.rona";
    ProjectSaveOptions packOptions;
    packOptions.autoPack = true;
    REQUIRE(saveProject(project.string(), comp, nullptr, &packOptions).ok);
    Composition loaded;
    REQUIRE(loadProject(project.string(), loaded).ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    REQUIRE(loaded.layers[0].clips[1].has_value());
    const Clip& loadedConverted = *loaded.layers[0].clips[0];
    REQUIRE(loadedConverted.clip_graph.has_value());
    const std::string video = clipEngineVideoFile(loadedConverted);
    const std::string audio = clipGraphAudioFile(loadedConverted);
    REQUIRE(!video.empty());
    REQUIRE(!audio.empty());
    REQUIRE(fs::exists(video));
    REQUIRE(fs::exists(audio));
    REQUIRE(video.find("video.mp4") != std::string::npos);
    REQUIRE(audio.find("audio.wav") != std::string::npos);
    REQUIRE(clipEngineVideoFile(loadedConverted) !=
            (dir / "video.mp4").generic_string());

    // Unconverted clips must not gain a clip_graph key when packaged/reloaded.
    const Clip& loadedLegacy = *loaded.layers[0].clips[1];
    REQUIRE_FALSE(loadedLegacy.clip_graph.has_value());
    REQUIRE(fs::exists(clipSourceMediaFile(loadedLegacy)));
}

TEST_CASE("ClipGraph compiles multiple media.audio lanes into one cached plan") {
    Clip clip = makeMediaClip();
    clip.clip_graph = clipGraphFromClip(clip);
    NodeGraphNode second;
    second.id = 5;
    second.type = "media.audio";
    second.params = json{{"asset", "C:/media/second.wav"},
                         {"volume_db", -6.0f},
                         {"sample_gain_db", 1.0f},
                         {"pan", -0.5f},
                         {"offset_seconds", 0.75f},
                         {"muted", false}};
    ClipAudioEdit edit;
    edit.adsr.attack_beats = 0.5f;
    edit.adsr.sustain = 0.7f;
    second.data = json{{"audio_edit", edit},
                       {"cue_points", json::array({1.0f})},
                       {"media_secs", 3.5}};
    clip.clip_graph->graph.nodes.push_back(second);
    // Route both audio nodes through an audio_mix into Clip Output's audio input.
    NodeGraphNode mix;
    mix.id = 6;
    mix.type = "audio_mix";
    clip.clip_graph->graph.nodes.push_back(mix);
    const NodeGraphNode* output = clipGraphOutputNode(*clip.clip_graph);
    REQUIRE(output != nullptr);
    auto& cables = clip.clip_graph->graph.cables;
    cables.erase(std::remove_if(cables.begin(), cables.end(),
                                [&](const NodeGraphCable& c) {
                                    return c.to == output->id && c.to_port == "audio";
                                }),
                 cables.end());
    cables.push_back(NodeGraphCable{3, "out", 6, "a"});
    cables.push_back(NodeGraphCable{5, "out", 6, "b"});
    cables.push_back(NodeGraphCable{6, "out", output->id, "audio"});

    std::vector<ClipGraphAudioLane> lanes;
    REQUIRE(clipGraphAudioLanes(clip, 120.0f, lanes));
    REQUIRE(lanes.size() == 2);
    REQUIRE(lanes[0].nodeId != lanes[1].nodeId);
    const ClipGraphAudioLane* firstLane = nullptr;
    const ClipGraphAudioLane* secondLane = nullptr;
    for (const ClipGraphAudioLane& lane : lanes) {
        if (lane.nodeId == 3) firstLane = &lane;
        if (lane.nodeId == 5) secondLane = &lane;
    }
    REQUIRE(firstLane != nullptr);
    REQUIRE(secondLane != nullptr);
    REQUIRE(firstLane->lane.asset.path == "C:/media/Beat 001.mov");
    REQUIRE(secondLane->lane.asset.path == "C:/media/second.wav");
    REQUIRE(firstLane->lane.asset.durationSeconds == Catch::Approx(10.0));
    REQUIRE(secondLane->lane.asset.durationSeconds == Catch::Approx(3.5));
    REQUIRE(secondLane->lane.volumeDb == Catch::Approx(-6.0f));
    REQUIRE(secondLane->lane.sampleGainDb == Catch::Approx(1.0f));
    REQUIRE(secondLane->lane.pan == Catch::Approx(-0.5f));
    REQUIRE(secondLane->lane.offsetSeconds == Catch::Approx(0.75));
    REQUIRE(secondLane->audioEdit.adsr.attack_beats == Catch::Approx(0.5f));
    REQUIRE(secondLane->audioEdit.adsr.sustain == Catch::Approx(0.7f));

    // The first active lane remains the single-lane compatibility view.
    syntetika::media::MediaLaneConfig single;
    REQUIRE(clipGraphAudioLane(clip, 120.0f, single));
    REQUIRE(single.nodeId == firstLane->nodeId);

    // Plan fingerprint changes on any lane edit, and muted lanes drop out.
    const uint64_t before = clipGraphAudioPlanFingerprint(clip, 120.0f);
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == "media.audio" && node.id == 5) node.params["pan"] = 0.4f;
    }
    const uint64_t afterPan = clipGraphAudioPlanFingerprint(clip, 120.0f);
    REQUIRE(afterPan != before);
    REQUIRE(clipGraphAudioLanes(clip, 120.0f, lanes));
    REQUIRE(lanes.size() == 2);
    REQUIRE(clipGraphAudioPlanFingerprint(clip, 120.0f) == afterPan);

    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == "media.audio" && node.id == 5) node.params["muted"] = true;
    }
    REQUIRE(clipGraphAudioPlanFingerprint(clip, 120.0f) != afterPan);
    REQUIRE(clipGraphAudioLanes(clip, 120.0f, lanes));
    REQUIRE(lanes.size() == 1);
    REQUIRE(lanes[0].nodeId == 3);
}

TEST_CASE("ClipGraph visual effect nodes route media.video through the node renderer") {
    Clip clip = makeMediaClip();
    clip.clip_graph = clipGraphFromClip(clip);
    REQUIRE_FALSE(clipGraphUsesNodeVisuals(clip));

    NodeGraphNode fx;
    fx.id = 6;
    fx.type = "colorize";
    fx.params = json{{"color", "#FF2020"}, {"amount", 1.0f}, {"brightness", 1.0f}};
    fx.data = json{{"view", true}};
    clip.clip_graph->graph.nodes.push_back(fx);
    for (NodeGraphCable& cable : clip.clip_graph->graph.cables) {
        if (cable.from == 1 && cable.to == 2 && cable.to_port == "video") {
            cable.from = 6;
            cable.from_port = "out";
        }
    }
    clip.clip_graph->graph.cables.push_back(NodeGraphCable{1, "out", 6, "in"});

    REQUIRE(clipGraphUsesNodeVisuals(clip));
    REQUIRE(clipEngineHasVideoLane(clip));
    const json visualJson = clipGraphNodeVisualJson(clip);
    NodeGraph visual = NodeGraph::fromJson(visualJson);
    const NodeGraphNode* output = nullptr;
    const NodeGraphNode* fxNode = nullptr;
    bool audioCableRemoved = true;
    for (const NodeGraphNode& node : visual.nodes) {
        if (node.type == "output") output = &node;
        if (node.id == 6 && node.type == "colorize") fxNode = &node;
        REQUIRE(node.type != "clip_output");
    }
    REQUIRE(output != nullptr);
    REQUIRE(output->id == 2);
    REQUIRE(fxNode != nullptr);
    bool fxFeedsOutput = false;
    for (const NodeGraphCable& cable : visual.cables) {
        if (cable.from == 3 && cable.to == 2) audioCableRemoved = false;
        if (cable.from == 6 && cable.to == 2 && cable.to_port == "in") fxFeedsOutput = true;
    }
    REQUIRE(audioCableRemoved);
    REQUIRE(fxFeedsOutput);
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(visual, compiled, &error));
}


TEST_CASE("Pure MIDI ClipGraph with a visual node renders through node visuals") {
    Clip midi;
    midi.id = 92;
    midi.name = "MIDI Visual";
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 4.0f;
    midi.midi_clip.notes = {{36, 0.0, 0.5, 0.9f, 1.0f}};
    REQUIRE(ensureClipGraph(midi));
    REQUIRE_FALSE(clipGraphUsesNodeVisuals(midi));
    REQUIRE_FALSE(clipEngineHasVideoLane(midi));

    NodeGraphNode strobe;
    strobe.id = 7;
    strobe.type = "strobe";
    if (const NodeTypeSpec* spec = findNodeType("strobe"))
        strobe.params = defaultParams(*spec);
    midi.clip_graph->graph.nodes.push_back(strobe);
    midi.clip_graph->graph.cables.push_back(NodeGraphCable{7, "out", 2, "video"});

    // The clip keeps its MIDI identity (layer instrument / audio routing) while the graph
    // now supplies a visual lane that must render through rona_nodes.
    REQUIRE(isPureMidiClipSource(midi.source));
    REQUIRE(clipGraphUsesNodeVisuals(midi));
    REQUIRE(clipGraphHasVideoLane(midi) == false); // no media.video node
    REQUIRE(clipEngineHasVideoLane(midi));

    // The canonical Transform node is inserted on load/reopen and pins its sliders.
    ensureClipTransformNode(midi);
    const NodeGraphNode* xform = clipGraphClipTransformNode(midi.clip_graph->graph);
    REQUIRE(xform != nullptr);
    bool strobeFeedsXform = false;
    bool xformFeedsOutput = false;
    bool midiFeedsOutput = false;
    for (const NodeGraphCable& cable : midi.clip_graph->graph.cables) {
        if (cable.from == 7 && cable.to == xform->id && cable.to_port == "in")
            strobeFeedsXform = true;
        if (cable.from == xform->id && cable.to == 2 && cable.to_port == "video")
            xformFeedsOutput = true;
        if (cable.from == 1 && cable.to == 2 && cable.to_port == "midi")
            midiFeedsOutput = true;
    }
    REQUIRE(strobeFeedsXform);
    REQUIRE(xformFeedsOutput);
    REQUIRE(midiFeedsOutput);

    const json visualJson = clipGraphNodeVisualJson(midi);
    NodeGraph visual = NodeGraph::fromJson(visualJson);
    bool hasStrobe = false;
    bool hasOutput = false;
    bool strobeToOutput = false;
    bool midiCableRemoved = true;
    for (const NodeGraphNode& node : visual.nodes) {
        if (node.type == "strobe") hasStrobe = true;
        if (node.type == "output") hasOutput = true;
        REQUIRE(node.type != "clip_output");
    }
    for (const NodeGraphCable& cable : visual.cables) {
        if (cable.from == 1 && cable.to == 2) midiCableRemoved = false;
        if (cable.from == xform->id && cable.to == 2 && cable.to_port == "in")
            strobeToOutput = true;
    }
    REQUIRE(hasStrobe);
    REQUIRE(hasOutput);
    REQUIRE(strobeToOutput);
    REQUIRE(midiCableRemoved);
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(visual, compiled, &error));
    MidiClipData midiData;
    REQUIRE(clipGraphMidiData(midi, midiData));
    REQUIRE(midiData.notes.size() == 1);
}

TEST_CASE("Auto ClipGraph is synthesized for media video, audio and MIDI clips") {
    // Video clip -> clip_graph v3 with video + audio lanes feeding clip_output.
    Clip video = makeMediaClip();
    REQUIRE(clipSupportsNodeGraph(video));
    REQUIRE(ensureClipGraph(video));
    REQUIRE(video.clip_graph.has_value());
    REQUIRE(video.clip_graph->kind == "clip_graph");
    REQUIRE(video.clip_graph->version == 5);
    REQUIRE(clipHasSplitMediaGraph(video));
    REQUIRE(clipGraphVideoNode(*video.clip_graph) != nullptr);
    REQUIRE(clipGraphAudioNode(*video.clip_graph) != nullptr);
    REQUIRE(clipGraphMidiNode(*video.clip_graph) == nullptr);
    // Default visual pipeline: media.video -> transform -> clip_output.
    REQUIRE(clipGraphClipTransformNode(video.clip_graph->graph) != nullptr);
    REQUIRE_FALSE(ensureClipGraph(video));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(video.clip_graph->graph, compiled, &error));

    // Audio-only media clip -> one audio lane + clip_output.
    Clip audio = makeMediaClip();
    audio.source = json{{"id", "ffmpeg_source"},
                        {"type", "obs"},
                        {"settings", json{{"local_file", "C:/media/Beat 001.wav"}}}};
    REQUIRE(ensureClipGraph(audio));
    REQUIRE(audio.clip_graph->kind == "clip_graph");
    REQUIRE(audio.clip_graph->version == 5);
    REQUIRE(clipGraphVideoNode(*audio.clip_graph) == nullptr);
    REQUIRE(clipGraphAudioNode(*audio.clip_graph) != nullptr);
    REQUIRE(audio.clip_graph->graph.nodes.size() == 2);
    REQUIRE(compileNodeGraph(audio.clip_graph->graph, compiled, &error));

    // Pure MIDI clip -> midi_clip -> clip_output.midi.
    Clip midi;
    midi.id = 91;
    midi.name = "MIDI Clip";
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 8.0f;
    midi.midi_clip.scale_root = 2;
    midi.midi_clip.notes = {{36, 0.0, 0.5, 0.9f, 1.0f}, {60, 1.0, 0.25, 0.7f, 0.5f}};
    REQUIRE(clipSupportsNodeGraph(midi));
    REQUIRE(ensureClipGraph(midi));
    REQUIRE(midi.clip_graph->kind == "clip_graph");
    REQUIRE(midi.clip_graph->version == 5);
    const NodeGraphNode* midiNode = clipGraphMidiNode(*midi.clip_graph);
    REQUIRE(midiNode != nullptr);
    REQUIRE(midiNode->data.contains("midi_clip"));
    REQUIRE(midiNode->data.at("notes").is_array());
    REQUIRE(midiNode->data.at("notes").size() == 2);
    REQUIRE(midiNode->params.at("length_beats").get<float>() == Catch::Approx(8.0f));
    REQUIRE(clipGraphOutputNode(*midi.clip_graph) != nullptr);
    REQUIRE(clipGraphMidiRoutesToLayer(midi));
    REQUIRE_FALSE(clipGraphHasClipInstrument(midi));
    REQUIRE_FALSE(clipGraphHasVideoLane(midi));
    REQUIRE_FALSE(clipGraphHasAudioLane(midi));
    REQUIRE_FALSE(clipEngineHasVideoLane(midi));
    REQUIRE_FALSE(clipNeedsEngineAudio(midi));
    REQUIRE(compileNodeGraph(midi.clip_graph->graph, compiled, &error));

    // Hybrid video + MIDI clip -> media lanes + midi_clip all wired to clip_output.
    Clip hybrid = makeMediaClip();
    hybrid.midi_clip = midi.midi_clip;
    REQUIRE(ensureClipGraph(hybrid));
    REQUIRE(clipGraphVideoNode(*hybrid.clip_graph) != nullptr);
    REQUIRE(clipGraphAudioNode(*hybrid.clip_graph) != nullptr);
    REQUIRE(clipGraphMidiNode(*hybrid.clip_graph) != nullptr);
    REQUIRE(clipGraphClipTransformNode(hybrid.clip_graph->graph) != nullptr);
    REQUIRE(hybrid.clip_graph->graph.nodes.size() == 5); // video, audio, transform, midi, output
    REQUIRE(hybrid.clip_graph->graph.cables.size() == 5); // video->transform, transform->output, audio, timeline, midi
    REQUIRE(compileNodeGraph(hybrid.clip_graph->graph, compiled, &error));

    // Non-media, non-MIDI clips stay legacy for now.
    Clip image;
    image.source = json{{"id", "image_source"},
                        {"settings", json{{"local_file", "C:/media/logo.png"}}}};
    REQUIRE_FALSE(clipSupportsNodeGraph(image));
    REQUIRE_FALSE(ensureClipGraph(image));
    REQUIRE_FALSE(image.clip_graph.has_value());
}

TEST_CASE("Warp audio edit and MIDI data stay canonical in nodes and mirror on Clip") {
    Clip clip = makeMediaClip();
    clip.midi_clip.length_beats = 4.0f;
    clip.midi_clip.notes = {{48, 0.0, 0.5, 0.9f, 1.0f}};
    REQUIRE(ensureClipGraph(clip));
    NodeGraphNode* audio = nullptr;
    NodeGraphNode* midi = nullptr;
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == "media.audio") audio = &node;
        if (node.type == "midi_clip") midi = &node;
    }
    REQUIRE(audio != nullptr);
    REQUIRE(midi != nullptr);

    // Warp/Audio panel writes through the node adapter; mirror follows.
    ClipAudioEdit edit = clip.audio_edit;
    edit.warp_enabled = true;
    edit.warp_markers = {AudioWarpMarker{0.0, 0.0}, AudioWarpMarker{96000.0, 4.0}};
    normalizeClipAudioEdit(edit);
    REQUIRE(clipGraphSetAudioEdit(clip, edit));
    REQUIRE(clip.audio_edit == edit);
    REQUIRE(audio->data.at("audio_edit").at("warp_enabled").get<bool>());
    ClipAudioEdit laneEdit;
    REQUIRE(clipGraphAudioEdit(clip, laneEdit));
    REQUIRE(laneEdit == edit);
    // Idempotent graph -> mirror sync after the node edit.
    REQUIRE_FALSE(syncClipFromClipGraph(clip));

    // Clip panel mirror edit flows back into the audio node.
    clip.sample_gain_db = 3.5f;
    clip.pitch = 0.75f;
    syncClipGraphFromClip(clip);
    REQUIRE(audio->params.at("sample_gain_db").get<float>() == Catch::Approx(3.5f));
    REQUIRE(audio->params.at("pitch").get<float>() == Catch::Approx(0.75f));

    // MIDI panel write goes to node data and mirror.
    MidiClipData changed = clip.midi_clip;
    changed.length_beats = 8.0f;
    changed.notes.push_back({52, 2.0, 0.25, 0.6f, 1.0f});
    REQUIRE(clipGraphSetMidiData(clip, changed));
    REQUIRE(clip.midi_clip == changed);
    REQUIRE(midi->data.at("midi_clip").get<MidiClipData>() == changed);
    REQUIRE(midi->data.at("notes").size() == 2);
    REQUIRE(midi->params.at("length_beats").get<float>() == Catch::Approx(8.0f));

    // Node Editor edits only data["notes"] and length_beats; mirror must follow.
    midi->data["notes"] = json::array({json{{"pitch", 50},
                                            {"start", 0.0},
                                            {"length", 0.5},
                                            {"velocity", 0.7},
                                            {"chance", 1.0}}});
    midi->params["length_beats"] = 2.0f;
    REQUIRE(syncClipFromClipGraph(clip));
    REQUIRE(clip.midi_clip.length_beats == Catch::Approx(2.0f));
    REQUIRE(clip.midi_clip.notes.size() == 1);
    REQUIRE(clip.midi_clip.notes.front().pitch == 50);
    REQUIRE_FALSE(syncClipFromClipGraph(clip));

    // Adding MIDI to a video clip without a midi node inserts and wires one.
    Clip video = makeMediaClip();
    REQUIRE(ensureClipGraph(video));
    REQUIRE(clipGraphMidiNode(*video.clip_graph) == nullptr);
    REQUIRE(clipGraphSetMidiData(video, changed));
    REQUIRE(clipGraphMidiNode(*video.clip_graph) != nullptr);
    REQUIRE(clipGraphMidiRoutesToLayer(video));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(video.clip_graph->graph, compiled, &error));
}

TEST_CASE("Clip instrument detaches default layer route and coexists with media audio") {
    // Pure MIDI clip with a clip instrument: MIDI -> Synth -> clip_output.audio.
    Clip midi;
    midi.id = 120;
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 4.0f;
    midi.midi_clip.notes = {{60, 0.0, 0.5, 0.8f, 1.0f}};
    REQUIRE(ensureClipGraph(midi));
    REQUIRE(clipGraphAddClipInstrument(midi, "synth"));
    REQUIRE(clipGraphHasClipInstrument(midi));
    LayerInstrumentSpec spec;
    REQUIRE(clipGraphClipInstrument(midi, spec));
    REQUIRE(spec.kind == "poly_synth");
    REQUIRE(spec.params.contains("wave"));
    REQUIRE_FALSE(clipGraphMidiRoutesToLayer(midi));
    REQUIRE_FALSE(clipGraphAddClipInstrument(midi, "drum_synth"));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(midi.clip_graph->graph, compiled, &error));

    // Manual split routing: re-adding MIDI -> clip_output.midi enables both instruments.
    const NodeGraphNode* midiNode = clipGraphMidiNode(*midi.clip_graph);
    const NodeGraphNode* outputNode = clipGraphOutputNode(*midi.clip_graph);
    REQUIRE(midiNode != nullptr);
    REQUIRE(outputNode != nullptr);
    midi.clip_graph->graph.cables.push_back(
        NodeGraphCable{midiNode->id, "midi", outputNode->id, "midi"});
    REQUIRE(clipGraphMidiRoutesToLayer(midi));
    REQUIRE(clipGraphHasClipInstrument(midi));
    REQUIRE(compileNodeGraph(midi.clip_graph->graph, compiled, &error));

    // Video + MIDI clip: adding a clip instrument sums media audio and instrument.
    Clip hybrid = makeMediaClip();
    hybrid.midi_clip = midi.midi_clip;
    REQUIRE(ensureClipGraph(hybrid));
    REQUIRE(clipGraphAddClipInstrument(hybrid, "synth"));
    REQUIRE(clipGraphHasClipInstrument(hybrid));
    REQUIRE_FALSE(clipGraphMidiRoutesToLayer(hybrid));
    bool hasMix = false;
    for (const NodeGraphNode& node : hybrid.clip_graph->graph.nodes)
        if (node.type == "audio_mix") hasMix = true;
    REQUIRE(hasMix);
    REQUIRE(compileNodeGraph(hybrid.clip_graph->graph, compiled, &error));
    std::vector<ClipGraphAudioLane> lanes;
    REQUIRE(clipGraphAudioLanes(hybrid, 120.0f, lanes));
    REQUIRE(lanes.size() == 1);

    // Manual Node Editor wiring: reconcile detaches the layer route only on first connect.
    Clip manual = makeMediaClip();
    manual.midi_clip = midi.midi_clip;
    REQUIRE(ensureClipGraph(manual));
    const NodeGraph previous = manual.clip_graph->graph;
    const NodeGraphNode* manualMidi = clipGraphMidiNode(*manual.clip_graph);
    const NodeGraphNode* manualOutput = clipGraphOutputNode(*manual.clip_graph);
    REQUIRE(manualMidi != nullptr);
    REQUIRE(manualOutput != nullptr);
    const uint32_t manualMidiId = manualMidi->id;
    const uint32_t manualOutputId = manualOutput->id;
    NodeGraphNode instrument;
    instrument.id = manual.clip_graph->graph.nextNodeId();
    instrument.type = "synth";
    if (const NodeTypeSpec* synthSpec = findNodeType("synth"))
        instrument.params = defaultParams(*synthSpec);
    const uint32_t instrumentId = instrument.id;
    manual.clip_graph->graph.nodes.push_back(instrument);
    manual.clip_graph->graph.cables.push_back(
        NodeGraphCable{manualMidiId, "midi", instrumentId, "in"});
    for (NodeGraphCable& cable : manual.clip_graph->graph.cables) {
        if (cable.to == manualOutputId && cable.to_port == "audio") {
            cable.from = instrumentId;
            cable.from_port = "out";
            break;
        }
    }
    REQUIRE(clipGraphReconcileAfterEdit(manual, previous));
    REQUIRE_FALSE(clipGraphMidiRoutesToLayer(manual));
    REQUIRE(clipGraphHasClipInstrument(manual));
    REQUIRE_FALSE(clipGraphReconcileAfterEdit(manual, previous));
}

TEST_CASE("ClipGraph v3 round-trips through project save/load and legacy clips upgrade on open") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-clipgraph-v3-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    auto comp = Composition::create_default();
    Clip midi;
    midi.id = 301;
    midi.name = "Auto MIDI";
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 8.0f;
    midi.midi_clip.notes = {{36, 0.0, 0.25, 0.9f, 1.0f}, {64, 1.0, 0.5, 0.8f, 0.75f}};
    REQUIRE(ensureClipGraph(midi));
    REQUIRE(clipGraphAddClipInstrument(midi, "drum_synth"));
    comp.layers[0].clips[0] = midi;

    Clip legacy = makeMediaClip();
    legacy.id = 302;
    legacy.name = "Legacy media";
    comp.layers[0].clips[1] = legacy;

    const fs::path first = dir / "v3.rona";
    REQUIRE(saveProject(first.string(), comp).ok);
    Composition loaded;
    REQUIRE(loadProject(first.string(), loaded).ok);
    REQUIRE(loaded.layers[0].clips[0].has_value());
    const Clip& loadedMidi = *loaded.layers[0].clips[0];
    REQUIRE(loadedMidi.clip_graph.has_value());
    REQUIRE(loadedMidi.clip_graph->kind == "clip_graph");
    REQUIRE(loadedMidi.clip_graph->version == 5);
    REQUIRE(clipGraphMidiNode(*loadedMidi.clip_graph) != nullptr);
    REQUIRE(clipGraphHasClipInstrument(loadedMidi));
    REQUIRE(loadedMidi.midi_clip == midi.midi_clip);
    LayerInstrumentSpec loadedSpec;
    REQUIRE(clipGraphClipInstrument(loadedMidi, loadedSpec));
    REQUIRE(loadedSpec.kind == "drum_synth");
    REQUIRE_FALSE(loaded.layers[0].clips[1]->clip_graph.has_value());

    // Legacy project opened -> graph synthesized; next save is canonical.
    Clip& openedLegacy = *loaded.layers[0].clips[1];
    REQUIRE(ensureClipGraph(openedLegacy));
    const fs::path second = dir / "v3-resaved.rona";
    REQUIRE(saveProject(second.string(), loaded).ok);
    Composition reloaded;
    REQUIRE(loadProject(second.string(), reloaded).ok);
    REQUIRE(reloaded.layers[0].clips[1]->clip_graph.has_value());
    REQUIRE(reloaded.layers[0].clips[1]->clip_graph->kind == "clip_graph");
    REQUIRE(reloaded.layers[0].clips[1]->in_point == Catch::Approx(0.5f));
    REQUIRE(reloaded.layers[0].clips[1]->source == legacy.source);
    REQUIRE(clipGraphVideoNode(*reloaded.layers[0].clips[1]->clip_graph) != nullptr);
    REQUIRE(clipGraphAudioNode(*reloaded.layers[0].clips[1]->clip_graph) != nullptr);

    // Duplicating a clip copies the whole graph + instrument data.
    Clip dup = midi;
    dup.id = 303;
    REQUIRE(dup.clip_graph == midi.clip_graph);
    REQUIRE(dup.midi_clip == midi.midi_clip);
    REQUIRE(dup.name == midi.name);
    REQUIRE(dup.source == midi.source);
}


TEST_CASE("ClipGraph v3 explicit MIDI routing, node deletion and audio lane edits stay consistent") {
    // Disconnecting midi_clip from clip_output.midi silences the layer route in v3.
    Clip midi;
    midi.id = 401;
    midi.source = makePureMidiClipSource();
    midi.midi_clip.notes = {{60, 0.0, 0.5, 0.8f, 1.0f}};
    REQUIRE(ensureClipGraph(midi));
    REQUIRE(clipGraphMidiRoutesToLayer(midi));
    const NodeGraphNode* midiNode = clipGraphMidiNode(*midi.clip_graph);
    const NodeGraphNode* outputNode = clipGraphOutputNode(*midi.clip_graph);
    REQUIRE(midiNode != nullptr);
    REQUIRE(outputNode != nullptr);
    midi.clip_graph->graph.cables.erase(
        std::remove_if(midi.clip_graph->graph.cables.begin(),
                       midi.clip_graph->graph.cables.end(),
                       [&](const NodeGraphCable& c) {
                           return c.from == midiNode->id && c.to == outputNode->id &&
                                  c.to_port == "midi";
                       }),
        midi.clip_graph->graph.cables.end());
    REQUIRE_FALSE(clipGraphMidiRoutesToLayer(midi));

    // Deleting the midi_clip node clears the legacy MIDI mirror (node is canonical).
    midi.clip_graph->graph.nodes.erase(
        std::remove_if(midi.clip_graph->graph.nodes.begin(),
                       midi.clip_graph->graph.nodes.end(),
                       [&](const NodeGraphNode& n) { return n.type == "midi_clip"; }),
        midi.clip_graph->graph.nodes.end());
    REQUIRE(syncClipFromClipGraph(midi));
    REQUIRE(midi.midi_clip.notes.empty());
    REQUIRE_FALSE(syncClipFromClipGraph(midi));

    // Adding an audio lane to a clip that already has a clip instrument sums both lanes.
    Clip hybrid = makeMediaClip();
    hybrid.midi_clip.notes = {{48, 0.0, 0.5, 0.8f, 1.0f}};
    REQUIRE(ensureClipGraph(hybrid));
    REQUIRE(clipGraphRemoveMediaLane(hybrid, true)); // start video + MIDI only
    REQUIRE(clipGraphAddClipInstrument(hybrid, "synth"));
    REQUIRE(clipGraphHasClipInstrument(hybrid));
    REQUIRE(clipGraphSetMediaAsset(hybrid, true, "C:/media/added.wav"));
    REQUIRE(clipGraphAudioNode(*hybrid.clip_graph) != nullptr);
    REQUIRE(clipGraphHasAudioLane(hybrid));
    REQUIRE(clipGraphHasClipInstrument(hybrid));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(hybrid.clip_graph->graph, compiled, &error));

    // Clip Panel audio_edit mirror edits reach the canonical media.audio node even for
    // a distinct audio lane asset.
    Clip distinct = makeMediaClip();
    REQUIRE(ensureClipGraph(distinct));
    REQUIRE(clipGraphSetMediaAsset(distinct, true, "C:/media/other.wav"));
    ClipAudioEdit edit = distinct.audio_edit;
    edit.warp_enabled = true;
    edit.warp_markers = {AudioWarpMarker{0.0, 0.0}, AudioWarpMarker{48000.0, 2.0}};
    normalizeClipAudioEdit(edit);
    distinct.audio_edit = edit;
    distinct.sample_gain_db = 4.0f;
    distinct.pitch = 0.75f;
    distinct.in_point = 0.25f;
    distinct.out_point = 1.75f;
    distinct.cue_points = {0.5f};
    syncClipGraphFromClip(distinct);
    REQUIRE(clipGraphSetAudioLaneState(distinct, edit, distinct.in_point, distinct.out_point,
                                       distinct.cue_point, distinct.cue_points,
                                       distinct.sample_gain_db, distinct.pitch, 1));
    ClipAudioEdit laneEdit;
    REQUIRE(clipGraphAudioEdit(distinct, laneEdit));
    REQUIRE(laneEdit == edit);
    syntetika::media::MediaLaneConfig lane;
    REQUIRE(clipGraphAudioLane(distinct, 120.0f, lane));
    REQUIRE(lane.asset.path == "C:/media/other.wav");
    REQUIRE(lane.sampleGainDb == Catch::Approx(4.0f));
    REQUIRE(lane.policy.pitch == Catch::Approx(0.75f));
    REQUIRE(lane.policy.in_point == Catch::Approx(0.25f));
    REQUIRE(lane.policy.out_point == Catch::Approx(1.75f));
    REQUIRE(lane.policy.direction == 1);

    // Pure MIDI clip + media lane: the generated media source becomes a real media clip.
    Clip pure;
    pure.id = 402;
    pure.source = makePureMidiClipSource();
    pure.midi_clip.notes = {{60, 0.0, 0.5, 0.8f, 1.0f}};
    REQUIRE(ensureClipGraph(pure));
    REQUIRE(clipGraphSetMediaAsset(pure, true, "C:/media/song.wav"));
    REQUIRE_FALSE(isPureMidiClipSource(pure.source));
    REQUIRE(clipSourceMediaFile(pure) == "C:/media/song.wav");
    REQUIRE(clipNeedsEngineAudio(pure));
    REQUIRE(clipGraphMidiNode(*pure.clip_graph) != nullptr);
    REQUIRE(clipGraphHasAudioLane(pure));
    REQUIRE(compileNodeGraph(pure.clip_graph->graph, compiled, &error));
}

TEST_CASE("ClipGraph timeline cable links media.audio to media.video and migrates v3") {
    Clip clip = makeMediaClip();
    clip.id = 501;
    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clip.clip_graph->version == 5);
    const auto* video = clipGraphVideoNode(*clip.clip_graph);
    const auto* audio = clipGraphAudioNode(*clip.clip_graph);
    REQUIRE(video != nullptr);
    REQUIRE(audio != nullptr);

    // Default AV graph wires the control cable media.audio.timeline -> media.video.timeline.
    auto links = clipGraphTimelineLinks(clip);
    REQUIRE(links.size() == 1);
    CHECK(links[0].first == audio->id);
    CHECK(links[0].second == video->id);
    CHECK(clipGraphTimelineDriverFor(clip, video->id) == audio->id);
    CHECK(clipGraphTimelineDriverFor(clip, audio->id) == 0);
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(clip.clip_graph->graph, compiled, &error));

    // Audio-only clips have no video timeline link.
    Clip audioOnly = clip;
    audioOnly.clip_graph.reset();
    audioOnly.id = 502;
    audioOnly.source = json{{"type", "obs"},
                                  {"id", "ffmpeg_source"},
                                  {"settings", json{{"is_local_file", true},
                                                          {"local_file", "C:/media/song.wav"}}}};
    REQUIRE(ensureClipGraph(audioOnly));
    CHECK(clipGraphVideoNode(*audioOnly.clip_graph) == nullptr);
    CHECK(clipGraphTimelineLinks(audioOnly).empty());

    // v3 -> v4 migration adds the default timeline cable exactly once.
    Clip v3 = makeMediaClip();
    v3.id = 503;
    REQUIRE(ensureClipGraph(v3));
    v3.clip_graph->version = 3;
    v3.clip_graph->graph.cables.erase(
        std::remove_if(v3.clip_graph->graph.cables.begin(), v3.clip_graph->graph.cables.end(),
                       [](const NodeGraphCable& c) { return c.to_port == "timeline"; }),
        v3.clip_graph->graph.cables.end());
    CHECK(clipGraphTimelineLinks(v3).empty());
    CHECK(ensureClipGraph(v3));
    CHECK(v3.clip_graph->version == 5);
    CHECK(clipGraphTimelineLinks(v3).size() == 1);
    CHECK_FALSE(ensureClipGraph(v3)); // idempotent
    CHECK(clipGraphTimelineLinks(v3).size() == 1);

    // Explicit disconnect in v4 persists: ensureClipGraph must not re-add the cable.
    v3.clip_graph->graph.cables.erase(
        std::remove_if(v3.clip_graph->graph.cables.begin(), v3.clip_graph->graph.cables.end(),
                       [](const NodeGraphCable& c) { return c.to_port == "timeline"; }),
        v3.clip_graph->graph.cables.end());
    CHECK_FALSE(ensureClipGraph(v3));
    CHECK(clipGraphTimelineLinks(v3).empty());
    CHECK(clipGraphTimelineDriverFor(v3, clipGraphVideoNode(*v3.clip_graph)->id) == 0);
}

TEST_CASE("ClipGraph MIDI mirror sync skips rewriting unchanged node data") {
    Clip clip;
    clip.id = 93;
    clip.source = makePureMidiClipSource();
    clip.midi_clip.length_beats = 4.0f;
    clip.midi_clip.notes = {{36, 0.0, 0.5, 0.9f, 1.0f}};
    REQUIRE(ensureClipGraph(clip));
    NodeGraphNode* midi = nullptr;
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes)
        if (node.type == "midi_clip") midi = &node;
    REQUIRE(midi != nullptr);
    const uint32_t midiId = midi->id;

    // Simulate a legacy/compact `data.notes` shape (no explicit chance field) in a graph
    // that is otherwise in sync with the Clip MIDI mirror.
    clip.clip_graph->graph.findNode(midiId)->data["notes"] =
        json::array({json{{"pitch", 36}, {"start", 0.0}, {"length", 0.5}, {"velocity", 0.9}}});
    const json before = clip.clip_graph->graph.toJson();

    // Graph -> Clip sync must not rewrite node data when MIDI values did not change.
    REQUIRE_FALSE(syncClipFromClipGraph(clip));
    REQUIRE(clip.clip_graph->graph.toJson() == before);

    // Clip -> graph sync on unrelated property edits must not re-normalise legacy note JSON
    // either (otherwise the source signature changes and 3D clips reload).
    syncClipGraphFromClip(clip);
    REQUIRE(clip.clip_graph->graph.toJson() == before);
}

TEST_CASE("ClipGraph media lanes honor beat loop span and muted timeline drivers") {
    Clip clip = makeMediaClip();
    clip.id = 601;
    clip.beat_loop = 2; // 1/2 bar division
    clip.beats = 4.0f;
    REQUIRE(ensureClipGraph(clip));
    std::vector<ClipGraphAudioLane> lanes;
    REQUIRE(clipGraphAudioLanes(clip, 120.0f, lanes));
    REQUIRE(lanes.size() == 1);
    CHECK(lanes[0].lane.policy.beat_loop_beats == Catch::Approx(2.0f));

    // Muted media.audio lanes are excluded from normal playback lanes but can still be
    // compiled as silent timeline drivers for a linked media.video node.
    REQUIRE(clipGraphSetAudioMuted(clip, true));
    CHECK_FALSE(clipGraphAudioLanes(clip, 120.0f, lanes));
    REQUIRE(clipGraphAudioLanes(clip, 120.0f, lanes, true));
    REQUIRE(lanes.size() == 1);
    CHECK(lanes[0].lane.muted);
    CHECK(clipGraphTimelineLinks(clip).size() == 1);
}

TEST_CASE("ClipGraph AV mirror takes audio params from media.audio and targets one lane") {
    Clip clip = makeMediaClip();
    clip.id = 701;
    REQUIRE(ensureClipGraph(clip));
    const NodeGraphNode* videoNode = clipGraphVideoNode(*clip.clip_graph);
    const NodeGraphNode* audioNode = clipGraphAudioNode(*clip.clip_graph);
    REQUIRE(videoNode);
    REQUIRE(audioNode);

    // Node Editor edits to media.audio (trim, direction, gain, pitch) must mirror into the
    // clip fields read by the Audio Clip panel even while media.video exists.
    NodeGraphNode* audio = clip.clip_graph->graph.findNode(audioNode->id);
    REQUIRE(audio != nullptr);
    audio->params["in_point"] = 1.25f;
    audio->params["out_point"] = 3.5f;
    audio->params["direction"] = "reverse";
    audio->params["sample_gain_db"] = -6.0f;
    audio->params["pitch"] = 0.5f;
    REQUIRE(syncClipFromClipGraph(clip));
    CHECK(clip.in_point == Catch::Approx(1.25f));
    CHECK(clip.out_point == Catch::Approx(3.5f));
    CHECK(clip.direction == 1);
    CHECK(clip.sample_gain_db == Catch::Approx(-6.0f));
    CHECK(clip.pitch == Catch::Approx(0.5f));

    // A second media.audio lane can be edited independently by node id; lane 1 keeps its
    // own params and audio_edit.
    const uint32_t firstAudioId = audioNode->id;
    NodeGraphNode second = *clip.clip_graph->graph.findNode(firstAudioId);
    second.id = 9;
    second.params["in_point"] = -1.0f;
    second.params["out_point"] = -1.0f;
    second.data["audio_edit"] = json::object();
    clip.clip_graph->graph.nodes.push_back(second);
    ClipAudioEdit edit;
    edit.warp_enabled = true;
    edit.warp_bpm = 120.0;
    edit.warp_markers = {{0.0, 0.0}, {48000.0, 2.0}};
    edit.warp_beats = 2.0;
    ClipAudioEdit editFirstBefore;
    REQUIRE(clipGraphAudioEditForNode(clip, firstAudioId, editFirstBefore));
    REQUIRE(clipGraphSetAudioLaneState(clip, edit, 2.0f, 4.0f, -1.0f, {}, -3.0f, 1.0f, 1, 9));
    const NodeGraphNode* firstAfter = clip.clip_graph->graph.findNode(firstAudioId);
    const NodeGraphNode* secondAfter = clip.clip_graph->graph.findNode(9);
    REQUIRE(firstAfter != nullptr);
    REQUIRE(secondAfter != nullptr);
    CHECK(firstAfter->params.value("in_point", 0.0f) == Catch::Approx(1.25f));
    CHECK(secondAfter->params.value("in_point", 0.0f) == Catch::Approx(2.0f));
    CHECK(secondAfter->params.value("out_point", 0.0f) == Catch::Approx(4.0f));
    CHECK(secondAfter->params.value("sample_gain_db", 0.0f) == Catch::Approx(-3.0f));
    ClipAudioEdit editFirst;
    ClipAudioEdit editSecond;
    REQUIRE(clipGraphAudioEditForNode(clip, firstAudioId, editFirst));
    REQUIRE(clipGraphAudioEditForNode(clip, 9, editSecond));
    CHECK(editFirst == editFirstBefore); // lane 1 audio_edit untouched by lane 2 edit
    CHECK(editSecond.warp_enabled);
    CHECK(editSecond.warp_markers.size() == 2);
    CHECK(clipGraphAudioFileForNode(clip, 9) == clipGraphAudioFileForNode(clip, audioNode->id));
}

TEST_CASE("ClipGraph replace media asset swaps audio+video and keeps effects") {
    Clip clip = makeMediaClip();
    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clipHasSplitMediaGraph(clip));

    // Clip-level effects/transform/modulation must survive a media replacement.
    Effect fx;
    fx.kind = "bloom";
    fx.params["intensity"] = Param{0.4f, {}};
    clip.effects.push_back(fx);
    clip.pre_transform_count = 1;
    clip.pos_x = 12.5f;
    clip.scale_x = 140.0f;
    clip.opacity = 0.65f;
    syncClipGraphFromClip(clip); // write the transform mirror into the canonical Transform node
    for (NodeGraphNode& n : clip.clip_graph->graph.nodes)
        if (n.type == "media.video") n.params["opacity"] = 0.65f;
    clip.blend = BlendMode::Add;
    clip.modulation["video/opacity"] = ModConfig{};
    const std::vector<Effect> savedEffects = clip.effects;
    const Effect savedTransform = clip.transform;
    const auto savedModulation = clip.modulation;

    // Graph-level visual effect: media.video -> colorize -> transform -> clip_output.
    NodeGraph& g = clip.clip_graph->graph;
    const NodeGraphNode* videoNode = clipGraphVideoNode(*clip.clip_graph);
    const NodeGraphNode* audioNode = clipGraphAudioNode(*clip.clip_graph);
    const NodeGraphNode* outputNode = clipGraphOutputNode(*clip.clip_graph);
    const NodeGraphNode* xformNode = clipGraphClipTransformNode(g);
    REQUIRE(videoNode != nullptr);
    REQUIRE(audioNode != nullptr);
    REQUIRE(outputNode != nullptr);
    REQUIRE(xformNode != nullptr);
    const uint32_t videoId = videoNode->id;
    const uint32_t audioId = audioNode->id;
    const uint32_t outputId = outputNode->id;
    const uint32_t xformId = xformNode->id;
    NodeGraphNode color;
    color.id = 9;
    color.type = "colorize";
    color.params = json{{"color", "#FF0000"}, {"amount", 0.5f}};
    g.nodes.push_back(color);
    g.cables.erase(std::remove_if(g.cables.begin(), g.cables.end(),
                                  [&](const NodeGraphCable& c) {
                                      return c.from == videoId && c.to == xformId &&
                                             c.to_port == "in";
                                  }),
                   g.cables.end());
    g.cables.push_back(NodeGraphCable{videoId, "out", 9, "in"});
    g.cables.push_back(NodeGraphCable{9, "out", xformId, "in"});

    // AV replacement: both lanes move to the new file, metadata is refreshed.
    REQUIRE(clipGraphReplaceMediaAsset(clip, "D:/media/New Clip.mp4", true, 4.25));
    CHECK(clipGraphVideoFile(clip) == "D:/media/New Clip.mp4");
    CHECK(clipGraphAudioFile(clip) == "D:/media/New Clip.mp4");
    CHECK(clip.source.at("settings").at("local_file") == "D:/media/New Clip.mp4");
    CHECK(clip.media_secs.has_value());
    CHECK(*clip.media_secs == Catch::Approx(4.25));
    CHECK(clip.cue_points.empty());
    ClipAudioEdit laneEdit;
    REQUIRE(clipGraphAudioEdit(clip, laneEdit));
    CHECK_FALSE(audioWarpValid(laneEdit));
    CHECK(clipGraphTimelineLinks(clip).size() == 1);
    // Effects, transform, modulation and the clip_graph effect node/cables are untouched.
    CHECK(clip.effects == savedEffects);
    CHECK(clip.transform == savedTransform);
    CHECK(clip.pre_transform_count == 1);
    CHECK(clip.pos_x == Catch::Approx(12.5f));
    CHECK(clip.scale_x == Catch::Approx(140.0f));
    CHECK(clip.opacity == Catch::Approx(0.65f));
    CHECK(clip.blend == BlendMode::Add);
    CHECK(clip.modulation == savedModulation);
    CHECK(clip.in_point == Catch::Approx(0.5f));
    CHECK(clip.out_point == Catch::Approx(4.5f));
    const NodeGraphNode* colorAfter = clip.clip_graph->graph.findNode(9);
    REQUIRE(colorAfter != nullptr);
    CHECK(colorAfter->type == "colorize");
    CHECK(colorAfter->params.value("color", "") == "#FF0000");
    auto hasCable = [&](uint32_t from, const char* fromPort, uint32_t to, const char* toPort) {
        for (const NodeGraphCable& c : clip.clip_graph->graph.cables)
            if (c.from == from && c.from_port == fromPort && c.to == to &&
                c.to_port == toPort)
                return true;
        return false;
    };
    CHECK(hasCable(videoId, "out", 9, "in"));
    CHECK(hasCable(9, "out", xformId, "in"));
    CHECK(hasCable(xformId, "out", outputId, "video"));
    CHECK(hasCable(audioId, "out", outputId, "audio"));
    CHECK(hasCable(audioId, "timeline", videoId, "timeline"));

    // Video-only replacement drops the paired audio lane but keeps graph effects.
    REQUIRE(clipGraphReplaceMediaAsset(clip, "D:/media/Silent.mov", false, 2.0));
    CHECK(clipGraphVideoFile(clip) == "D:/media/Silent.mov");
    CHECK(clipGraphAudioNode(*clip.clip_graph) == nullptr);
    CHECK_FALSE(clipGraphHasAudioLane(clip));
    CHECK(clipGraphTimelineLinks(clip).empty());
    CHECK(clip.clip_graph->graph.findNode(9) != nullptr);
    CHECK(hasCable(videoId, "out", 9, "in"));
    CHECK(hasCable(9, "out", xformId, "in"));
    CHECK(clip.effects == savedEffects);
    CHECK(clip.media_secs.has_value());
    CHECK(*clip.media_secs == Catch::Approx(2.0));

    // A later AV replacement brings the audio lane back and re-links the timeline cable.
    REQUIRE(clipGraphReplaceMediaAsset(clip, "D:/media/With Audio.mp4", true, 6.0));
    const NodeGraphNode* audioBack = clipGraphAudioNode(*clip.clip_graph);
    REQUIRE(audioBack != nullptr);
    CHECK(audioBack->params.value("asset", "") == "D:/media/With Audio.mp4");
    CHECK(clipGraphTimelineLinks(clip).size() == 1);
    CHECK(hasCable(audioBack->id, "out", outputId, "audio"));
    CHECK(hasCable(audioBack->id, "timeline", videoId, "timeline"));
    CHECK(clip.clip_graph->graph.findNode(9) != nullptr);
    CHECK(clip.effects == savedEffects);
    CHECK(clip.pos_x == Catch::Approx(12.5f));
}

TEST_CASE("ClipGraph default graph is source -> transform -> clip_output (v5)") {
    Clip clip = makeMediaClip();
    clip.pos_x = 12.0f;
    clip.pos_y = -8.0f;
    clip.scale_x = 140.0f;
    clip.scale_y = 80.0f;
    clip.rotation_z = 30.0f;
    clip.anchor_x = 1.0f;
    clip.anchor_y = -1.0f;

    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clip.clip_graph->version == 5);
    REQUIRE(clip.clip_graph->kind == "clip_graph");
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph);
    const NodeGraphNode* audio = clipGraphAudioNode(*clip.clip_graph);
    const NodeGraphNode* output = clipGraphOutputNode(*clip.clip_graph);
    const NodeGraphNode* xform = clipGraphClipTransformNode(graph);
    REQUIRE(video != nullptr);
    REQUIRE(audio != nullptr);
    REQUIRE(output != nullptr);
    REQUIRE(xform != nullptr);
    REQUIRE(xform->type == "transform");

    // media.video -> transform -> clip_output.video (audio + timeline untouched).
    auto hasCable = [&](uint32_t from, const char* fromPort, uint32_t to, const char* toPort) {
        for (const NodeGraphCable& c : graph.cables)
            if (c.from == from && c.from_port == fromPort && c.to == to &&
                c.to_port == toPort)
                return true;
        return false;
    };
    CHECK(hasCable(video->id, "out", xform->id, "in"));
    CHECK(hasCable(xform->id, "out", output->id, "video"));
    CHECK_FALSE(hasCable(video->id, "out", output->id, "video"));
    CHECK(hasCable(audio->id, "out", output->id, "audio"));
    CHECK(hasCable(audio->id, "timeline", video->id, "timeline"));

    // The canonical Transform node mirrors the Clip panel transform values:
    // `scale` is the uniform master (100%) and scale_x/scale_y hold the absolute W/H.
    CHECK(xform->params.value("pos_x", 0.0f) == Catch::Approx(12.0f));
    CHECK(xform->params.value("pos_y", 0.0f) == Catch::Approx(-8.0f));
    CHECK(xform->params.value("scale", 0.0f) == Catch::Approx(100.0f));
    CHECK(xform->params.value("scale_x", 0.0f) == Catch::Approx(140.0f));
    CHECK(xform->params.value("scale_y", 0.0f) == Catch::Approx(80.0f));
    CHECK(xform->params.value("rotation", 0.0f) == Catch::Approx(30.0f));
    CHECK(xform->params.value("anchor_x", 0.0f) == Catch::Approx(1.0f));
    CHECK(xform->params.value("anchor_y", 0.0f) == Catch::Approx(-1.0f));
    CHECK(xform->data.value("clip_transform", false));
    CHECK(xform->data.value("clip_transform_schema", 0) == 2);

    // A lone canonical Transform does not route a media clip through the node renderer;
    // native media applies the node params through the scene-item transform.
    CHECK_FALSE(clipGraphUsesNodeVisuals(clip));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    // The canonical node is the single transform module and executes in the graph renderer
    // (the clip-level transform is not applied on top of it).
    const size_t xformIdx = compiled.index_by_id.at(xform->id);
    const size_t videoIdx = compiled.index_by_id.at(video->id);
    const size_t outputIdx = compiled.index_by_id.at(output->id);
    CHECK_FALSE(compiledNodeBypassed(compiled, xformIdx));
    CHECK(compiled.inputs.at(outputIdx).at("video") == xformIdx);
    CHECK(compiled.inputs.at(xformIdx).at("in") == videoIdx);

    // Adding a real visual effect switches the lane to the node renderer.
    NodeGraphNode colorize;
    colorize.id = graph.nextNodeId();
    colorize.type = "colorize";
    colorize.params = json{{"color", "#FF0000"}, {"amount", 0.5f}};
    clip.clip_graph->graph.nodes.push_back(colorize);
    REQUIRE(clipGraphUsesNodeVisuals(clip));
}

TEST_CASE("Clip transform mirrors to and from the Node Editor Transform node") {
    Clip clip = makeMediaClip();
    REQUIRE(ensureClipGraph(clip));
    const NodeGraphNode* xform = clipGraphClipTransformNode(clip.clip_graph->graph);
    REQUIRE(xform != nullptr);
    const uint32_t xformId = xform->id;

    // Clip panel slider edits -> canonical node params.
    clip.pos_x = 25.0f;
    clip.pos_y = -15.0f;
    clip.scale_x = 175.0f;
    clip.scale_y = 60.0f;
    clip.rotation_z = -45.0f;
    clip.anchor_x = -1.0f;
    clip.anchor_y = 1.0f;
    syncClipGraphFromClip(clip);
    xform = clipGraphClipTransformNode(clip.clip_graph->graph);
    REQUIRE(xform != nullptr);
    CHECK(xform->params.value("pos_x", 0.0f) == Catch::Approx(25.0f));
    CHECK(xform->params.value("pos_y", 0.0f) == Catch::Approx(-15.0f));
    CHECK(xform->params.value("scale", 0.0f) == Catch::Approx(100.0f));
    CHECK(xform->params.value("scale_x", 0.0f) == Catch::Approx(175.0f));
    CHECK(xform->params.value("scale_y", 0.0f) == Catch::Approx(60.0f));
    CHECK(xform->params.value("rotation", 0.0f) == Catch::Approx(-45.0f));
    CHECK(xform->params.value("anchor_x", 0.0f) == Catch::Approx(-1.0f));
    CHECK(xform->params.value("anchor_y", 0.0f) == Catch::Approx(1.0f));

    // Node Editor edits -> Clip panel mirror (node is the source of truth).
    NodeGraphNode* node = clip.clip_graph->graph.findNode(xformId);
    REQUIRE(node != nullptr);
    node->params["pos_x"] = -30.0f;
    node->params["pos_y"] = 22.5f;
    node->params["scale"] = 100.0f;
    node->params["scale_x"] = 90.0f;
    node->params["scale_y"] = 90.0f;
    node->params["rotation"] = 12.0f;
    node->params["anchor_x"] = 0.0f;
    node->params["anchor_y"] = 0.0f;
    REQUIRE(syncClipFromClipGraph(clip));
    CHECK(clip.pos_x == Catch::Approx(-30.0f));
    CHECK(clip.pos_y == Catch::Approx(22.5f));
    CHECK(clip.scale_x == Catch::Approx(90.0f));
    CHECK(clip.scale_y == Catch::Approx(90.0f));
    CHECK(clip.rotation_z == Catch::Approx(12.0f));
    CHECK(clip.anchor_x == Catch::Approx(0.0f));
    CHECK(clip.anchor_y == Catch::Approx(0.0f));
    CHECK_FALSE(syncClipFromClipGraph(clip)); // idempotent
}

TEST_CASE("ClipGraph v4 migrates to v5 with a seeded Transform node") {
    Clip clip = makeMediaClip();
    REQUIRE(ensureClipGraph(clip));
    // Simulate a saved v4 graph: remove the canonical transform and restore direct edge.
    NodeGraph& g = clip.clip_graph->graph;
    const uint32_t xformId = clipGraphClipTransformNode(g)->id;
    g.nodes.erase(std::remove_if(g.nodes.begin(), g.nodes.end(),
                                 [&](const NodeGraphNode& n) { return n.id == xformId; }),
                  g.nodes.end());
    const uint32_t videoId = clipGraphVideoNode(*clip.clip_graph)->id;
    const uint32_t outputId = clipGraphOutputNode(*clip.clip_graph)->id;
    g.cables.erase(std::remove_if(g.cables.begin(), g.cables.end(),
                                  [&](const NodeGraphCable& c) {
                                      return c.from == xformId || c.to == xformId;
                                  }),
                   g.cables.end());
    g.cables.push_back(NodeGraphCable{videoId, "out", outputId, "video"});
    clip.clip_graph->version = 4;
    clip.pos_x = 18.0f;
    clip.scale_x = 133.0f;
    clip.scale_y = 77.0f;
    clip.rotation_z = 21.0f;

    REQUIRE(ensureClipGraph(clip));
    CHECK(clip.clip_graph->version == 5);
    const NodeGraphNode* xform = clipGraphClipTransformNode(clip.clip_graph->graph);
    REQUIRE(xform != nullptr);
    CHECK(xform->params.value("pos_x", 0.0f) == Catch::Approx(18.0f));
    CHECK(xform->params.value("scale_x", 0.0f) == Catch::Approx(133.0f));
    CHECK(xform->params.value("scale_y", 0.0f) == Catch::Approx(77.0f));
    CHECK(xform->params.value("rotation", 0.0f) == Catch::Approx(21.0f));
    CHECK(clip.pos_x == Catch::Approx(18.0f));
    CHECK_FALSE(ensureClipGraph(clip)); // idempotent
}

TEST_CASE("rona_nodes source graph gets the default source -> transform -> output chain") {
    Clip clip;
    clip.id = 950;
    clip.name = "Pattern";
    clip.pos_x = 14.0f;
    clip.pos_y = -6.0f;
    clip.scale_x = 125.0f;
    clip.scale_y = 125.0f;
    clip.rotation_z = 9.0f;
    NodeGraph graph = NodeGraph::createDefault();
    clip.source = json{{"id", "rona_nodes"},
                       {"type", "obs"},
                       {"label", "Nodes"},
                       {"settings", json{{"graph", graph.toJson()},
                                         {"width", 1280},
                                         {"height", 720}}}};
    // createDefault already ships source -> transform -> output.
    REQUIRE(clipGraphClipTransformNode(graph) != nullptr);
    REQUIRE(graph.nodes.size() == 3);

    // Legacy source graph without a transform node is migrated on demand.
    NodeGraph legacy = graph;
    const uint32_t xformId = clipGraphClipTransformNode(legacy)->id;
    legacy.nodes.erase(std::remove_if(legacy.nodes.begin(), legacy.nodes.end(),
                                      [&](const NodeGraphNode& n) { return n.id == xformId; }),
                       legacy.nodes.end());
    legacy.cables.clear();
    legacy.cables.push_back(NodeGraphCable{1, "out", 2, "in"});
    clip.source["settings"]["graph"] = legacy.toJson();
    REQUIRE(ensureClipTransformNode(clip));
    const NodeGraph migrated = NodeGraph::fromJson(clip.source["settings"]["graph"]);
    const NodeGraphNode* xform = clipGraphClipTransformNode(migrated);
    REQUIRE(xform != nullptr);
    CHECK(xform->params.value("pos_x", 0.0f) == Catch::Approx(14.0f));
    CHECK(xform->params.value("pos_y", 0.0f) == Catch::Approx(-6.0f));
    CHECK(xform->params.value("scale_x", 0.0f) == Catch::Approx(125.0f));
    CHECK(xform->params.value("rotation", 0.0f) == Catch::Approx(9.0f));
    auto hasCable = [&](uint32_t from, uint32_t to) {
        for (const NodeGraphCable& c : migrated.cables)
            if (c.from == from && c.to == to) return true;
        return false;
    };
    CHECK(hasCable(1, xform->id));
    CHECK(hasCable(xform->id, 2));
    CHECK_FALSE(ensureClipTransformNode(clip)); // idempotent

    // Clip panel edits rewrite the source graph's Transform node params.
    clip.pos_x = -20.0f;
    clip.scale_y = 50.0f;
    clip.rotation_z = -33.0f;
    REQUIRE(syncClipTransformNodeFromClip(clip));
    const NodeGraph afterWrite = NodeGraph::fromJson(clip.source["settings"]["graph"]);
    const NodeGraphNode* written = clipGraphClipTransformNode(afterWrite);
    REQUIRE(written != nullptr);
    CHECK(written->params.value("pos_x", 0.0f) == Catch::Approx(-20.0f));
    CHECK(written->params.value("scale_x", 0.0f) == Catch::Approx(125.0f));
    CHECK(written->params.value("scale_y", 0.0f) == Catch::Approx(50.0f));
    CHECK(written->params.value("rotation", 0.0f) == Catch::Approx(-33.0f));

    // Node Editor edits flow back into the Clip mirror.
    NodeGraph edited = afterWrite;
    NodeGraphNode* node = nullptr;
    for (NodeGraphNode& n : edited.nodes)
        if (clipGraphNodeIsClipTransform(n)) node = &n;
    REQUIRE(node != nullptr);
    node->params["pos_y"] = 11.0f;
    node->params["scale_x"] = 200.0f;
    node->params["scale_y"] = 200.0f;
    node->params["rotation"] = 45.0f;
    clip.source["settings"]["graph"] = edited.toJson();
    REQUIRE(syncClipTransformFromNode(clip));
    CHECK(clip.pos_x == Catch::Approx(-20.0f));
    CHECK(clip.pos_y == Catch::Approx(11.0f));
    CHECK(clip.scale_x == Catch::Approx(200.0f));
    CHECK(clip.scale_y == Catch::Approx(200.0f));
    CHECK(clip.rotation_z == Catch::Approx(45.0f));
    CHECK_FALSE(syncClipTransformFromNode(clip));
}

TEST_CASE("Transform node adoption respects existing in-graph modulation cables") {
    // A plain source -> transform -> output chain is adopted as the canonical transform.
    NodeGraph plain = NodeGraph::createDefault();
    float posX = 0.0f, posY = 0.0f, scaleX = 100.0f, scaleY = 100.0f, rot = 0.0f, ax = 0.0f,
          ay = 0.0f;
    REQUIRE_FALSE(ensureClipTransformNodeInGraph(plain, posX, posY, scaleX, scaleY, rot, ax, ay));
    const NodeGraphNode* canonical = clipGraphClipTransformNode(plain);
    REQUIRE(canonical != nullptr);
    CHECK(canonical->id == 3);

    // A transform modulated by an LFO cable stays an effect; a new canonical transform is
    // inserted after it, right before output.
    NodeGraph modulated = NodeGraph::createDefault();
    NodeGraphNode* existing = nullptr;
    for (NodeGraphNode& n : modulated.nodes)
        if (n.type == "transform") existing = &n;
    REQUIRE(existing != nullptr);
    if (!existing->data.is_object()) existing->data = json::object();
    existing->data.erase("clip_transform");
    const uint32_t existingId = existing->id;
    NodeGraphNode lfo;
    lfo.id = 10;
    lfo.type = "lfo";
    if (const NodeTypeSpec* spec = findNodeType("lfo")) lfo.params = defaultParams(*spec);
    modulated.nodes.push_back(lfo);
    modulated.cables.push_back(NodeGraphCable{10, "out", existingId, "rotation"});
    REQUIRE(ensureClipTransformNodeInGraph(modulated, 5.0f, 6.0f, 110.0f, 120.0f, 30.0f, 0.0f,
                                           0.0f));
    const NodeGraphNode* inserted = clipGraphClipTransformNode(modulated);
    REQUIRE(inserted != nullptr);
    CHECK(inserted->id != existingId);
    CHECK(inserted->params.value("pos_x", 0.0f) == Catch::Approx(5.0f));
    // existing modulated transform -> inserted canonical transform -> output (id 2).
    auto hasCable = [&](uint32_t from, uint32_t to, const char* toPort) {
        for (const NodeGraphCable& c : modulated.cables)
            if (c.from == from && c.to == to && c.to_port == toPort) return true;
        return false;
    };
    CHECK(hasCable(existingId, inserted->id, "in"));
    CHECK(hasCable(inserted->id, 2, "in"));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(modulated, compiled, &error));
    // Both transforms execute: the modulated effect transform first, then the canonical
    // clip transform (the single clip transform module).
    CHECK_FALSE(compiledNodeBypassed(compiled, compiled.index_by_id.at(inserted->id)));
    CHECK_FALSE(compiledNodeBypassed(compiled, compiled.index_by_id.at(existingId)));
    CHECK(compiled.inputs.at(compiled.index_by_id.at(2)).at("in") ==
          compiled.index_by_id.at(inserted->id));
}

TEST_CASE("Transform params normalize legacy schema and migrate transform modulation") {
    // rona_nodes clip with a pre-schema-2 canonical Transform node (scale was absolute).
    Clip clip;
    clip.id = 960;
    clip.name = "Legacy transform";
    clip.source = json{{"id", "rona_nodes"},
                       {"type", "obs"},
                       {"settings", json{{"width", 1280}, {"height", 720}}}};
    NodeGraph graph = NodeGraph::createDefault();
    NodeGraphNode* xform = nullptr;
    for (NodeGraphNode& n : graph.nodes)
        if (n.type == "transform") xform = &n;
    REQUIRE(xform != nullptr);
    const uint32_t xformId = xform->id;
    // Simulate the earlier representation: absolute master scale duplicated into scale_x.
    xform->params["pos_x"] = 15.0f;
    xform->params["scale"] = 150.0f;
    xform->params["scale_x"] = 150.0f;
    xform->params["scale_y"] = 80.0f;
    if (!xform->data.is_object()) xform->data = json::object();
    xform->data.erase("clip_transform_schema");
    // Legacy clip-level Transform modulation from the removed Clip Transform card.
    ModConfig posMod;
    posMod.mode = ModMode::Timeline;
    posMod.base = 15.0f;
    posMod.min = -200.0f;
    posMod.max = 200.0f;
    posMod.modMin = -200.0f;
    posMod.modMax = 200.0f;
    clip.modulation["transform/pos_x"] = posMod;
    ModConfig rotMod;
    rotMod.mode = ModMode::Timeline;
    rotMod.base = 0.0f;
    rotMod.min = -180.0f;
    rotMod.max = 180.0f;
    rotMod.modMin = -180.0f;
    rotMod.modMax = 180.0f;
    clip.modulation["transform/rotation"] = rotMod;
    graph.exposed.clear();
    clip.source["settings"]["graph"] = graph.toJson();

    REQUIRE(ensureClipTransformNode(clip));
    const NodeGraph migrated = NodeGraph::fromJson(clip.source["settings"]["graph"]);
    const NodeGraphNode* node = clipGraphClipTransformNode(migrated);
    REQUIRE(node != nullptr);
    // Schema 2: master multiplier 100, absolute per-axis W/H preserved.
    CHECK(node->data.value("clip_transform_schema", 0) == 2);
    CHECK(node->params.value("scale", 0.0f) == Catch::Approx(100.0f));
    CHECK(node->params.value("scale_x", 0.0f) == Catch::Approx(150.0f));
    CHECK(node->params.value("scale_y", 0.0f) == Catch::Approx(80.0f));
    CHECK(clip.scale_x == Catch::Approx(150.0f));
    CHECK(clip.scale_y == Catch::Approx(80.0f));
    CHECK(clip.pos_x == Catch::Approx(15.0f));

    // Legacy transform/* modulation moved to pinned param channels and exposed for the panel.
    CHECK(clip.modulation.find("transform/pos_x") == clip.modulation.end());
    CHECK(clip.modulation.find("transform/rotation") == clip.modulation.end());
    const std::string posKey = "param/" + std::to_string(xformId) + ":pos_x";
    const std::string rotKey = "param/" + std::to_string(xformId) + ":rotation";
    REQUIRE(clip.modulation.find(posKey) != clip.modulation.end());
    REQUIRE(clip.modulation.find(rotKey) != clip.modulation.end());
    CHECK(clip.modulation[posKey].mode == ModMode::Timeline);
    CHECK(clip.modulation[rotKey].mode == ModMode::Timeline);
    CHECK(migrated.isExposed(xformId, "pos_x"));
    CHECK(migrated.isExposed(xformId, "rotation"));
    CHECK_FALSE(ensureClipTransformNode(clip)); // idempotent
}

TEST_CASE("ClipGraph routing drops disconnected video/audio lanes and invalidates plan cache") {
    Clip clip = makeMediaClip();
    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clip.clip_graph.has_value());
    NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph);
    const NodeGraphNode* audio = clipGraphAudioNode(*clip.clip_graph);
    const NodeGraphNode* output = clipGraphOutputNode(*clip.clip_graph);
    REQUIRE(video != nullptr);
    REQUIRE(audio != nullptr);
    REQUIRE(output != nullptr);
    REQUIRE(output->type == "clip_output");

    const std::vector<NodeGraphCable> originalCables = graph.cables;
    CHECK(clipGraphVideoRouteActive(clip));
    CHECK(clipGraphHasVideoLane(clip));
    CHECK(clipGraphHasAudioLane(clip));
    CHECK(clipGraphNodeRoutesToOutput(clip, video->id, "video"));
    CHECK(clipGraphNodeRoutesToOutput(clip, audio->id, "audio"));
    CHECK_FALSE(clipGraphNodeRoutesToOutput(clip, video->id, "audio"));
    CHECK_FALSE(clipUsesHardwareVideoPath(clip));
    NodeGraphNode* videoNode = clip.clip_graph->graph.findNode(video->id);
    REQUIRE(videoNode != nullptr);
    videoNode->data["rona_hw_decode"] = true;
    CHECK(clipUsesHardwareVideoPath(clip));
    videoNode->data.erase("rona_hw_decode");
    CHECK_FALSE(clipUsesHardwareVideoPath(clip));
    CHECK(clipGraphTimelineDriverFor(clip, video->id) == audio->id);

    const uint64_t fingerprintBefore = clipGraphAudioPlanFingerprint(clip, 120.0f);
    std::vector<syntetika::media::MediaLaneConfig> lanes;
    REQUIRE(clipGraphToLanes(clip, 120.0f, lanes));
    const size_t lanesBefore = lanes.size();
    REQUIRE(lanesBefore >= 2);

    // Disconnecting media.audio -> clip_output.audio removes the audio lane immediately
    // (without touching the video lane) and changes the audio plan cache fingerprint.
    graph.cables.erase(
        std::remove_if(graph.cables.begin(), graph.cables.end(),
                       [&](const NodeGraphCable& c) {
                           return c.to == output->id && c.to_port == "audio";
                       }),
        graph.cables.end());
    CHECK_FALSE(clipGraphNodeRoutesToOutput(clip, audio->id, "audio"));
    CHECK_FALSE(clipGraphHasAudioLane(clip));
    CHECK(clipPlaybackAudioFile(clip).empty());
    CHECK_FALSE(clipNeedsEngineAudio(clip));
    CHECK(clipGraphHasVideoLane(clip));
    CHECK(clipGraphTimelineDriverFor(clip, video->id) == 0);
    CHECK(clipGraphAudioPlanFingerprint(clip, 120.0f) != fingerprintBefore);
    lanes.clear();
    REQUIRE(clipGraphToLanes(clip, 120.0f, lanes));
    CHECK(lanes.size() == lanesBefore - 1);
    bool hasAudioLane = false;
    for (const auto& lane : lanes)
        if (lane.kind == syntetika::media::MediaLaneKind::Audio) hasAudioLane = true;
    CHECK_FALSE(hasAudioLane);

    // Disconnecting the final video cable makes the video route inactive, so the renderer
    // no longer creates/plays a legacy media source for the clip.
    graph.cables.erase(
        std::remove_if(graph.cables.begin(), graph.cables.end(),
                       [&](const NodeGraphCable& c) {
                           return c.to == output->id && c.to_port == "video";
                       }),
        graph.cables.end());
    CHECK_FALSE(clipGraphVideoRouteActive(clip));
    CHECK_FALSE(clipGraphNodeRoutesToOutput(clip, video->id, "video"));
    CHECK_FALSE(clipGraphHasVideoLane(clip));
    CHECK_FALSE(clipNeedsEngineAudio(clip));
    lanes.clear();
    CHECK_FALSE(clipGraphToLanes(clip, 120.0f, lanes));
    CHECK(lanes.empty());

    // Reconnecting the cables restores the exact previous route and cache fingerprint.
    graph.cables = originalCables;
    CHECK(clipGraphVideoRouteActive(clip));
    CHECK(clipGraphHasVideoLane(clip));
    CHECK(clipGraphHasAudioLane(clip));
    CHECK(clipGraphAudioPlanFingerprint(clip, 120.0f) == fingerprintBefore);
    lanes.clear();
    REQUIRE(clipGraphToLanes(clip, 120.0f, lanes));
    CHECK(lanes.size() == lanesBefore);
}

TEST_CASE("Transform sliders are pinned by default and user unpinning persists") {
    // ClipGraph (media) default: canonical transform sliders are exposed immediately.
    Clip clip = makeMediaClip();
    REQUIRE(ensureClipGraph(clip));
    const NodeGraphNode* xform = clipGraphClipTransformNode(clip.clip_graph->graph);
    REQUIRE(xform != nullptr);
    const uint32_t xformId = xform->id;
    for (const char* key : {"pos_x", "pos_y", "scale", "scale_x", "scale_y", "rotation",
                            "anchor_x", "anchor_y"}) {
        CHECK(clip.clip_graph->graph.isExposed(xformId, key));
    }
    // User unpins one slider in the Node Editor; ensureClipGraph must not re-pin it.
    clip.clip_graph->graph.setExposed(xformId, "pos_x", false);
    REQUIRE_FALSE(ensureClipGraph(clip));
    CHECK_FALSE(clip.clip_graph->graph.isExposed(xformId, "pos_x"));
    CHECK(clip.clip_graph->graph.isExposed(xformId, "pos_y"));
    // A source with no Transform node yet (e.g. Test Card dropped into a cell) gets the
    // node inserted + all sliders pinned on first ensure.
    Clip card;
    card.id = 970;
    card.name = "Test Card";
    NodeGraph graph;
    NodeGraphNode testcard;
    testcard.id = 1;
    testcard.type = "testcard";
    if (const NodeTypeSpec* s = findNodeType("testcard")) testcard.params = defaultParams(*s);
    NodeGraphNode out;
    out.id = 2;
    out.type = "output";
    graph.nodes = {testcard, out};
    graph.cables = {NodeGraphCable{1, "out", 2, "in"}};
    card.source = json{{"id", "rona_nodes"},
                       {"type", "obs"},
                       {"label", "Test Card"},
                       {"settings", json{{"graph", graph.toJson()},
                                         {"width", 1280},
                                         {"height", 720}}}};
    REQUIRE(ensureClipTransformNode(card));
    const NodeGraph built = NodeGraph::fromJson(card.source["settings"]["graph"]);
    const NodeGraphNode* inserted = clipGraphClipTransformNode(built);
    REQUIRE(inserted != nullptr);
    for (const char* key : {"pos_x", "pos_y", "scale", "scale_x", "scale_y", "rotation",
                            "anchor_x", "anchor_y"}) {
        CHECK(built.isExposed(inserted->id, key));
    }
    // Unpin pos_x, re-run ensure: stays unpinned.
    NodeGraph unpinned = built;
    unpinned.setExposed(inserted->id, "pos_x", false);
    card.source["settings"]["graph"] = unpinned.toJson();
    REQUIRE_FALSE(ensureClipTransformNode(card));
    const NodeGraph after = NodeGraph::fromJson(card.source["settings"]["graph"]);
    CHECK_FALSE(after.isExposed(inserted->id, "pos_x"));
    CHECK(after.isExposed(inserted->id, "rotation"));
}
