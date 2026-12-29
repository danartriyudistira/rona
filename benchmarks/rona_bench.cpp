#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <unordered_set>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rona/domain/clip_index.h"
#include "rona/domain/clip_runtime_plan.h"
#include "rona/domain/model.h"
#include "rona/domain/placement_runtime.h"
#include "rona/domain/timeline_playback.h"
#include "rona/domain/undo_snapshot.h"
#include "rona/domain/modulation.h"
#include "rona/domain/transform.h"
#include "rona/project/project.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "media/audio_analysis.h"
#include "media/audio_fft.h"
#include "media/audio_peaks.h"
#include "media/audio_stretch.h"
#include "media/audio_warp.h"
#include "syntetika/media/clip_runtime.h"
#include "syntetika/media/hap_transcode.h"

using json = nlohmann::json;

namespace {

constexpr int kRate = 48000;

class SinePcm final : public rona::media::PcmReader {
public:
    explicit SinePcm(double seconds, double hz = 220.0) {
        frames_ = static_cast<int64_t>(seconds * kRate);
        left_.resize(static_cast<size_t>(frames_));
        right_.resize(static_cast<size_t>(frames_));
        for (int64_t i = 0; i < frames_; ++i) {
            const double t = static_cast<double>(i) / kRate;
            left_[static_cast<size_t>(i)] =
                static_cast<float>(0.35 * std::sin(2.0 * 3.14159265358979323846 * hz * t));
            right_[static_cast<size_t>(i)] =
                static_cast<float>(0.35 * std::sin(2.0 * 3.14159265358979323846 * hz * 1.5 * t));
        }
    }
    int sampleRate() const override { return kRate; }
    int channels() const override { return 2; }
    int64_t frames() const override { return frames_; }
    void read(int channel, int64_t startFrame, int count, float* out) const override {
        const auto& src = channel == 0 ? left_ : right_;
        for (int i = 0; i < count; ++i) {
            const int64_t frame = startFrame + i;
            out[i] = (frame >= 0 && frame < frames_) ? src[static_cast<size_t>(frame)] : 0.0f;
        }
    }

private:
    int64_t frames_ = 0;
    std::vector<float> left_;
    std::vector<float> right_;
};

struct Result {
    std::string id;
    std::string module;
    std::string unit;
    int iterations = 0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
    double maxMs = 0.0;
    double msPerOp = 0.0;
    double opsPerSec = 0.0;
};

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t mid = values.size() / 2;
    if (values.size() % 2 == 0) return 0.5 * (values[mid - 1] + values[mid]);
    return values[mid];
}

template <typename Fn>
Result measure(const char* id, const char* module, const char* unit, int iterations,
               Fn&& fn) {
    fn(); // warm-up
    std::vector<double> samples;
    samples.reserve(static_cast<size_t>(iterations));
    for (int i = 0; i < iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        const auto end = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    Result r;
    r.id = id;
    r.module = module;
    r.unit = unit;
    r.iterations = iterations;
    r.medianMs = median(samples);
    r.maxMs = *std::max_element(samples.begin(), samples.end());
    std::vector<double> sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    r.p95Ms = sorted[std::min(sorted.size() - 1,
                              static_cast<size_t>(std::floor(0.95 * (sorted.size() - 1))))];
    r.msPerOp = r.medianMs;
    r.opsPerSec = r.medianMs > 0.0 ? 1000.0 / r.medianMs : 0.0;
    std::printf("BENCH %-32s module=%-12s unit=%-22s median=%9.3f ms p95=%9.3f ms ops/s=%10.1f\n",
                r.id.c_str(), r.module.c_str(), r.unit.c_str(), r.medianMs, r.p95Ms,
                r.opsPerSec);
    std::fflush(stdout);
    return r;
}

std::string cpuName() {
#if defined(_WIN32)
    const char* name = std::getenv("PROCESSOR_IDENTIFIER");
    return name ? name : "unknown";
#else
    return "unknown";
#endif
}

} // namespace

int main(int argc, char** argv) {
    std::string jsonPath;
    std::string writeProjectPath;
    std::string videoAssetOverride;
    std::string audioAssetOverride;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json" && i + 1 < argc) jsonPath = argv[++i];
        else if (arg == "--write-project" && i + 1 < argc) writeProjectPath = argv[++i];
        else if (arg == "--video-asset" && i + 1 < argc) videoAssetOverride = argv[++i];
        else if (arg == "--audio-asset" && i + 1 < argc) audioAssetOverride = argv[++i];
    }

    std::vector<Result> results;

    // 1. Domain modulation + transform math (per-frame/per-slider CPU cost).
    {
        rona::core::ModConfig cfg;
        cfg.mode = rona::core::ModMode::BpmSync;
        cfg.beats = 1.0f;
        cfg.shape = rona::core::ModShape::Sine;
        rona::core::ModContext ctx;
        ctx.beat = 12.34;
        float sink = 0.0f;
        results.push_back(measure("domain.modulation_eval", "domain", "100k evals", 7, [&] {
            for (int i = 0; i < 100000; ++i) {
                ctx.beat += 0.0001;
                sink += rona::core::evaluateModulation(cfg, ctx);
            }
        }));
        (void)sink;
        rona::core::Clip clip;
        clip.scale_x = 112.0f;
        clip.scale_y = 88.0f;
        clip.pos_x = 12.0f;
        clip.rotation_z = 14.0f;
        rona::core::TransformRect rect;
        results.push_back(measure("domain.transform_rect", "domain", "100k rects", 7, [&] {
            for (int i = 0; i < 100000; ++i) {
                clip.rotation_z += 0.01f;
                rect = rona::core::clipItemRect(clip, 1920.0f, 1080.0f, 1920.0f, 1080.0f);
            }
        }));
        (void)rect;
    }

    // 2. Node graph compile / node catalog lookup (graph edits and per-frame prep).
    {
        rona::core::NodeGraph graph = rona::core::NodeGraph::createDefault();
        rona::core::CompiledGraph compiled;
        results.push_back(measure("nodes.compile_graph", "nodes", "2000 compiles", 7, [&] {
            for (int i = 0; i < 2000; ++i) {
                std::string error;
                rona::core::compileNodeGraph(graph, compiled, &error);
            }
        }));
        const rona::core::NodeTypeSpec* last = nullptr;
        results.push_back(measure("nodes.spec_lookup", "nodes", "100k lookups", 7, [&] {
            for (int i = 0; i < 100000; ++i) {
                last = rona::core::findNodeType((i & 1) ? "solid" : "blend");
            }
        }));
        (void)last;
    }

    // 3. MIDI sequencer engine (control-rate work for sequencer/MIDI modules).
    {
        rona::core::SequencerConfig cfg;
        cfg.mode = rona::core::SequencerMode::Drum;
        cfg.seed = 7;
        rona::core::MidiSequencerEngine engine;
        engine.configure(cfg);
        rona::core::ClockContext clock;
        std::array<rona::core::ScheduledMidiEvent, 128> events{};
        rona::core::ModulationPacket mod;
        uint64_t tick = 0;
        size_t lastCount = 0;
        results.push_back(measure("midi.sequencer_eval", "midi", "20k eval ranges", 7, [&] {
            for (int i = 0; i < 20000; ++i) {
                tick += 240;
                lastCount = engine.evaluateTickRange(clock, tick, tick + 240, events.data(),
                                                     events.size(), &mod);
            }
        }));
        (void)lastCount;
    }

    // 4. Audio DSP: FFT analyzer, Bungee stretch, peaks, tempo analysis, warp cache.
    {
        SinePcm source(60.0, 220.0);
        rona::media::FftAnalyzer fft(kRate);
        std::vector<float> left(512), right(512);
        for (int i = 0; i < 512; ++i) {
            left[static_cast<size_t>(i)] = static_cast<float>(0.3 * std::sin(i * 0.1));
            right[static_cast<size_t>(i)] = left[static_cast<size_t>(i)];
        }
        results.push_back(measure("audio.fft_5s", "audio", "5 s audio blocks", 7, [&] {
            for (int i = 0; i < 469; ++i)
                fft.pushStereoPlanar(left.data(), right.data(), 512, 1.0f);
        }));
        auto stretch = [&](const char* id, double rate) {
            auto pcm = std::make_shared<SinePcm>(60.0, 220.0);
            rona::media::StretchVoice voice(pcm);
            voice.setRate(rate);
            voice.seek(0.0);
            std::vector<float> outL(512), outR(512);
            results.push_back(measure(id, "audio", "5 s audio blocks", 5, [&] {
                voice.seek(0.0);
                for (int i = 0; i < 469; ++i)
                    voice.render(outL.data(), outR.data(), 512);
            }));
        };
        stretch("audio.bungee_0.5x", 0.5);
        stretch("audio.bungee_1.0x", 1.0);
        stretch("audio.bungee_2.0x", 2.0);

        SinePcm peaksSource(30.0, 220.0);
        rona::media::AudioPeaks peaks;
        results.push_back(measure("audio.peaks_30s", "audio", "30 s PCM", 5, [&] {
            peaks = rona::media::buildAudioPeaks(peaksSource);
        }));
        (void)peaks;

        double detected = 0.0;
        results.push_back(measure("audio.tempo_analysis_30s", "audio", "30 s PCM", 3, [&] {
            detected = rona::media::detectTempo(peaksSource, 0, peaksSource.frames());
        }));
        (void)detected;

        rona::media::WarpRenderParams warp;
        warp.path = "synthetic";
        warp.markers = {{0.0, 0.0}, {240000.0, 4.0}, {480000.0, 8.0}};
        warp.playStart = 0.0;
        warp.playEnd = 8.0;
        warp.warpBeats = 8.0;
        warp.bpm = 120.0;
        warp.mode = "stretch";
        warp.outputSampleRate = kRate;
        results.push_back(measure("audio.warp_cache_4s", "audio", "4 s warp cache", 3, [&] {
            auto cache = rona::media::renderWarpCache(std::make_shared<SinePcm>(60.0, 220.0),
                                                       warp, nullptr);
            (void)cache;
        }));
    }

    // 5. Media transport clock + HAP command builder.
    {
        std::vector<syntetika::media::MediaLaneConfig> lanes;
        for (int i = 0; i < 8; ++i) {
            syntetika::media::MediaLaneConfig lane;
            lane.nodeId = static_cast<uint32_t>(i + 1);
            lane.kind = (i % 2 == 0) ? syntetika::media::MediaLaneKind::Video
                                     : syntetika::media::MediaLaneKind::Audio;
            lane.asset.id = static_cast<uint64_t>(i + 1);
            lane.asset.path = "synthetic";
            lane.asset.durationSeconds = 120.0;
            lane.asset.hasVideo = i % 2 == 0;
            lane.asset.hasAudio = true;
            lane.policy.play_mode = syntetika::media::PlayMode::Loop;
            lane.policy.in_point = 0.5f;
            lane.policy.out_point = 8.0f;
            lanes.push_back(lane);
        }
        syntetika::media::ClipRuntime runtime;
        runtime.load(lanes, 120.0f);
        results.push_back(measure("media.clip_runtime_10s", "media", "10 s @ 60 Hz, 8 lanes", 7, [&] {
            runtime.restart();
            runtime.play();
            for (int i = 0; i < 600; ++i) runtime.advance(1.0 / 60.0);
        }));
        syntetika::media::HapTranscodeOptions hopts;
        hopts.inputPath = "C:/media/clip.mp4";
        hopts.outputPath = "C:/media/clip_hapq.mov";
        hopts.preset = syntetika::media::HapPreset::HapQ;
        results.push_back(measure("media.hap_args_builder", "media", "100k builds", 7, [&] {
            for (int i = 0; i < 100000; ++i) {
                auto args = syntetika::media::buildHapFfmpegArgs(hopts, "C:/media/part.mov");
                (void)args;
            }
        }));
    }

    // 6. Project/model serialization (save/open + undo snapshot path).
    {
        rona::core::Composition comp = rona::core::Composition::create_default();
        for (int l = 0; l < static_cast<int>(comp.layers.size()); ++l) {
            for (int c = 0; c < static_cast<int>(comp.layers[static_cast<size_t>(l)].clips.size()); ++c) {
                if ((l + c) % 3 != 0) continue;
                rona::core::Clip clip;
                clip.id = static_cast<uint64_t>(l * 100 + c + 1);
                clip.name = "Benchmark clip";
                clip.source = json{{"type", "obs"},
                                   {"id", "ffmpeg_source"},
                                   {"settings", {{"local_file", "C:/media/clip.mp4"}}}};
                clip.audio_edit.warp_enabled = true;
                clip.audio_edit.warp_loop_beats = 4.0;
                clip.audio_edit.warp_markers = {{0.0, 0.0}, {480000.0, 8.0}};
                comp.layers[static_cast<size_t>(l)].clips[static_cast<size_t>(c)] = clip;
            }
        }
        rona::core::Composition decoded;
        results.push_back(measure("core.model_json_roundtrip", "core", "20 roundtrips", 7, [&] {
            for (int i = 0; i < 20; ++i) {
                json encoded = comp;
                decoded = encoded.get<rona::core::Composition>();
            }
        }));
        (void)decoded;
    }

    // 7. Auto ClipGraph v3 8x16 project: JSON size, undo snapshot cost, save/load.
    {
        rona::core::Composition comp = rona::core::Composition::create_default();
        while (comp.columns.size() < 16)
            comp.columns.push_back(rona::core::Column{
                "Column " + std::to_string(comp.columns.size() + 1)});
        while (comp.layers.size() < 8) {
            rona::core::Layer layer;
            layer.name = "Layer " + std::to_string(comp.layers.size() + 1);
            comp.layers.push_back(std::move(layer));
        }
        for (auto& layer : comp.layers) layer.clips.assign(16, std::nullopt);

        const std::filesystem::path tmp =
            std::filesystem::temp_directory_path() / "rona-bench-clipgraph";
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        std::filesystem::create_directories(tmp, ec);
        const std::filesystem::path mediaVideo = tmp / "video.mp4";
        const std::filesystem::path mediaAudio = tmp / "audio.wav";
        { std::ofstream out(mediaVideo, std::ios::binary); out << "video"; }
        { std::ofstream out(mediaAudio, std::ios::binary); out << "audio"; }
        const std::string videoPath =
            videoAssetOverride.empty() ? mediaVideo.generic_string() : videoAssetOverride;
        const std::string audioPath =
            audioAssetOverride.empty() ? mediaAudio.generic_string() : audioAssetOverride;

        uint64_t nextId = 1;
        for (size_t l = 0; l < comp.layers.size(); ++l) {
            for (size_t c = 0; c < comp.layers[l].clips.size(); ++c) {
                rona::core::Clip clip;
                clip.id = nextId++;
                clip.name = "Clip " + std::to_string(clip.id);
                const bool midiClip = ((l + c) % 2) == 1;
                if (midiClip) {
                    clip.source = rona::core::makePureMidiClipSource();
                    clip.midi_clip.length_beats = 8.0f;
                    clip.midi_clip.notes.reserve(16);
                    for (int n = 0; n < 16; ++n) {
                        clip.midi_clip.notes.push_back(
                            {36 + (n % 12) * 2, n * 0.5, 0.25, 0.8f, 1.0f});
                    }
                } else {
                    clip.source = json{
                        {"type", "obs"},
                        {"id", "ffmpeg_source"},
                        {"settings", json{{"is_local_file", true},
                                          {"local_file", videoPath},
                                          {"looping", true}}}};
                    clip.media_secs = 12.0;
                    clip.in_point = 0.5f;
                    clip.out_point = 8.5f;
                    if ((l + c) % 4 == 0) {
                        clip.audio_edit.warp_enabled = true;
                        clip.audio_edit.warp_loop_beats = 4.0;
                        clip.audio_edit.warp_markers = {{0.0, 0.0}, {48000.0, 4.0}};
                    }
                }
                rona::core::ensureClipGraph(clip);
                if (midiClip && (l + c) % 4 == 3)
                    rona::core::clipGraphAddClipInstrument(clip, "synth");
                comp.layers[l].clips[c] = std::move(clip);
            }
        }
        comp.next_id = nextId;

        if (!writeProjectPath.empty()) {
            const auto saved = rona::core::saveProject(writeProjectPath, comp);
            std::printf("MEASURE write_project path=%s ok=%d bytes=%zu\n",
                        writeProjectPath.c_str(), saved.ok ? 1 : 0,
                        std::filesystem::exists(writeProjectPath)
                            ? static_cast<size_t>(std::filesystem::file_size(writeProjectPath))
                            : 0u);
            std::fflush(stdout);
        }

        const std::string encoded = json(comp).dump();
        std::printf("MEASURE clipgraph_v3_8x16 json_bytes=%zu per_clip_bytes=%zu\n",
                    encoded.size(), encoded.size() / 128);
        std::fflush(stdout);

        results.push_back(measure("core.clipgraph_v3_json_roundtrip", "core",
                                  "8x16 graph roundtrip", 5, [&] {
            json j = comp;
            rona::core::Composition decoded = j.get<rona::core::Composition>();
            (void)decoded;
        }));

        size_t snapshotCount = 0;
        results.push_back(measure("core.clipgraph_v3_snapshot40", "core",
                                  "40 undo snapshots", 5, [&] {
            std::vector<rona::core::Composition> snaps;
            snaps.reserve(40);
            for (int i = 0; i < 40; ++i) snaps.push_back(comp);
            snapshotCount = snaps.size();
        }));
        (void)snapshotCount;
        std::printf("MEASURE clipgraph_v3_snapshot40 json_bytes_est=%zu\n",
                    encoded.size() * 40);
        std::fflush(stdout);

        size_t sharedHistoryBytes = 0;
        results.push_back(measure("core.undo_shared_edit40", "core",
                                  "40 shared undo snapshots", 5, [&] {
            rona::core::UndoSnapshot baseline = rona::core::UndoSnapshot::capture(comp);
            rona::core::Composition live = comp;
            std::deque<rona::core::UndoSnapshot> history;
            for (int i = 0; i < 40; ++i) {
                if (live.layers.empty() || live.layers[0].clips.empty() ||
                    !live.layers[0].clips[0])
                    break;
                live.layers[0].clips[0]->name = "Edit " + std::to_string(i);
                const rona::core::UndoSnapshot* previous =
                    history.empty() ? &baseline : &history.back();
                history.push_back(rona::core::UndoSnapshot::capture(live, previous));
                if (history.size() > 40) history.pop_front();
            }
            std::unordered_set<const rona::core::Clip*> seen;
            std::vector<const rona::core::Clip*> ptrs;
            size_t total = baseline.metadataBytes();
            auto addSnapshot = [&](const rona::core::UndoSnapshot& snap) {
                total += snap.metadataBytes();
                ptrs.clear();
                snap.collectClipPointers(ptrs);
                for (const rona::core::Clip* clip : ptrs)
                    if (seen.insert(clip).second)
                        total += rona::core::estimateClipBytes(*clip);
            };
            addSnapshot(baseline);
            for (const auto& snap : history) addSnapshot(snap);
            sharedHistoryBytes = total;
        }));
        std::printf("MEASURE undo_shared_edit40 history_bytes=%zu "
                    "naive_copy_bytes_est=%zu\n",
                    sharedHistoryBytes, encoded.size() * 41);
        std::fflush(stdout);

        results.push_back(measure("core.clipgraph_v3_sync_8x16", "core",
                                  "1 pass 128 clips", 5, [&] {
            for (auto& layer : comp.layers)
                for (auto& slot : layer.clips)
                    if (slot) rona::core::syncClipGraphFromClip(*slot);
        }));

        const std::filesystem::path projectPath = tmp / "bench-8x16.rona";
        rona::core::Composition loaded;
        results.push_back(measure("core.clipgraph_v3_save_load", "core",
                                  "8x16 project save+load", 3, [&] {
            const auto saved = rona::core::saveProject(projectPath.string(), comp);
            if (!saved.ok) std::printf("BENCH_SAVE_ERROR %s\n", saved.error.c_str());
            const auto opened = rona::core::loadProject(projectPath.string(), loaded);
            if (!opened.ok) std::printf("BENCH_LOAD_ERROR %s\n", opened.error.c_str());
        }));
        const auto projectBytes = std::filesystem::file_size(projectPath, ec);
        std::printf("MEASURE clipgraph_v3_project file_bytes=%llu\n",
                    static_cast<unsigned long long>(ec ? 0 : projectBytes));
        std::fflush(stdout);
        std::filesystem::remove_all(tmp, ec);
    }

    // 7. Timeline: runtime plan compile, seek/scrub playback, placement runtime apply.
    {
        rona::core::Composition comp = rona::core::Composition::create_default();
        comp.layers.resize(4);
        rona::core::ensureLayerIds(comp);
        rona::core::Clip graphClip;
        graphClip.id = 500;
        graphClip.name = "Timeline Bench";
        graphClip.source = json{{"id", "rona_media"}, {"path", "C:/media/clip.mp4"}};
        graphClip.media_secs = 10.0;
        rona::core::ensureClipGraph(graphClip);
        rona::core::NodeGraphNode fx;
        fx.id = graphClip.clip_graph ? graphClip.clip_graph->graph.nextNodeId() : 10;
        fx.type = "gltf_mesh";
        fx.params = json{{"path", "C:/media/model.glb"}};
        if (graphClip.clip_graph) graphClip.clip_graph->graph.nodes.push_back(fx);
        comp.clips[graphClip.id] = graphClip;
        for (int l = 0; l < static_cast<int>(comp.layers.size()); ++l) {
            for (int c = 0; c < static_cast<int>(comp.layers[static_cast<size_t>(l)].clips.size()); ++c)
                comp.layers[static_cast<size_t>(l)].clips[static_cast<size_t>(c)] = graphClip;
        }
        int64_t nextPlacement = 1;
        for (uint64_t layerId : {comp.layers[0].id, comp.layers[1].id, comp.layers[2].id,
                                 comp.layers[3].id}) {
            for (int k = 0; k < 4; ++k) {
                comp.timeline.placements.push_back(rona::core::Placement{
                    static_cast<uint64_t>(nextPlacement++), graphClip.id, layerId,
                    static_cast<int64_t>(k) * 3840, 3840, 0, true, "P"});
            }
        }
        comp.timeline.loop = rona::core::TimelineLoop{true, 0, 15360};
        rona::core::ensureTimelinePages(comp);
        results.push_back(measure("timeline.plan_compile", "timeline", "1k plan compiles", 7,
                                  [&] {
            size_t sink = 0;
            for (int i = 0; i < 1000; ++i)
                sink += rona::core::compileClipRuntimePlan(comp, graphClip).lanes.size();
            (void)sink;
        }));
        results.push_back(measure("timeline.playback_seek_scrub", "timeline",
                                  "1k seek/scrub steps", 7, [&] {
            rona::core::TimelinePlayback playback;
            playback.configure(comp);
            playback.play();
            for (int i = 0; i < 1000; ++i) {
                const int64_t tick = (i * 37) % 15360;
                if (i % 2 == 0) playback.scrubTo(tick);
                else playback.seek(tick);
            }
        }));
        results.push_back(measure("timeline.playback_advance", "timeline",
                                  "60s playback @ 60Hz (16 placements)", 7, [&] {
            rona::core::TimelinePlayback playback;
            playback.configure(comp);
            playback.play();
            for (int i = 0; i < 3600; ++i) (void)playback.advanceTicks(64.0);
        }));
        {
            // Two pages for quantized switch timing cost.
            rona::core::Composition pageComp = comp;
            const uint64_t page2 = rona::core::addTimelinePage(pageComp, "Page 2");
            (void)page2;
            results.push_back(measure("timeline.page_switch", "timeline",
                                      "1k queued page switches", 7, [&] {
                rona::core::TimelinePlayback playback;
                playback.configure(pageComp);
                playback.play();
                const uint64_t first = pageComp.timeline_pages[0].id;
                const uint64_t second = pageComp.timeline_pages[1].id;
                for (int i = 0; i < 1000; ++i) {
                    playback.requestPageSwitch(i % 2 == 0 ? second : first, true);
                    (void)playback.advanceTicks(64.0 * 200.0);
                }
            }));
        }
        results.push_back(measure("timeline.placement_apply_seek", "timeline",
                                  "1k seek events + placement service", 7, [&] {
            rona::core::TimelinePlayback playback;
            playback.configure(comp);
            playback.play();
            rona::core::PlacementRuntimeService service;
            for (int i = 0; i < 1000; ++i) {
                const int64_t tick = (i * 37) % 15360;
                const auto events = playback.seek(tick);
                (void)service.apply(comp, events,
                                    rona::core::PlaybackTick::fromPlayback(playback));
            }
            service.reset();
        }));
    }

    std::printf("BENCH_DONE cases=%zu\n", results.size());
    if (!jsonPath.empty()) {
        json out;
        out["schema"] = "rona-bench/1";
        out["cpu"] = cpuName();
        out["results"] = json::array();
        for (const Result& r : results) {
            out["results"].push_back({{"id", r.id},
                                      {"module", r.module},
                                      {"unit", r.unit},
                                      {"iterations", r.iterations},
                                      {"medianMs", r.medianMs},
                                      {"p95Ms", r.p95Ms},
                                      {"maxMs", r.maxMs},
                                      {"msPerOp", r.msPerOp},
                                      {"opsPerSec", r.opsPerSec}});
        }
        std::ofstream file(jsonPath, std::ios::binary | std::ios::trunc);
        file << out.dump(2);
    }
    return 0;
}
