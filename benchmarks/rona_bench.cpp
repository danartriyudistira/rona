#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rona/domain/model.h"
#include "rona/domain/modulation.h"
#include "rona/domain/transform.h"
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
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json" && i + 1 < argc) jsonPath = argv[++i];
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
