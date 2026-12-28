#include "media/cook_job.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "media/hap_convert.h"
#include "nodes/core/node_graph.h"
#include "nodes/runtime/audio_runtime.h"
#include "nodes/runtime/node_graph_preview.h"
#include "rona/domain/timeline.h"
#include "rona/engine/layer_synth_engine.h"
#include "rona/project/project.h"
#include "syntetika/media/hap_transcode.h"

namespace rona::media {
namespace {

namespace fs = std::filesystem;

std::atomic<uint64_t> gCookPartCounter{0};

std::string isoNowUtc() {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}

std::string temporaryPathFor(const std::string& outputPath) {
    if (outputPath.empty()) return {};
    const QFileInfo info(QString::fromStdString(outputPath));
    const QString dir = info.absolutePath();
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QStringLiteral("mov") : info.suffix();
    const QString part = base + QStringLiteral(".part.") +
                         QString::number(QCoreApplication::applicationPid()) +
                         QLatin1Char('.') +
                         QString::number(gCookPartCounter.fetch_add(1) + 1) +
                         QLatin1Char('.') + suffix;
    return QDir(dir).filePath(part).toStdString();
}

std::string lowerCopy(std::string value) {
    for (char& c : value)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

/// Resolves relative media/asset paths inside a clip snapshot against the project
/// directory so offline rendering sees the same files as playback after project load.
void resolveClipRelativeAssets(core::Clip& clip, const std::string& projectDir) {
    if (projectDir.empty()) return;
    core::Composition temp;
    core::Layer layer;
    layer.clips.resize(1);
    layer.clips[0] = clip;
    temp.layers.push_back(std::move(layer));

    const std::vector<core::MediaResourceInfo> resources =
        core::scanCompositionMedia(temp, nullptr);
    std::map<std::string, std::string> mapping;
    for (const core::MediaResourceInfo& res : resources) {
        if (res.originalPath.empty()) continue;
        // Relative paths recorded on Windows may use backslashes; treat them as separators
        // when a project is cooked on macOS/Linux.
        std::string relative = res.originalPath;
        for (char& c : relative)
            if (c == '\\') c = '/';
        const fs::path path(relative);
        if (path.is_absolute()) continue;
        const fs::path resolved = fs::path(projectDir) / path;
        std::error_code ec;
        if (fs::is_regular_file(resolved, ec)) {
            mapping[res.originalPath] = resolved.lexically_normal().string();
        }
    }
    if (!mapping.empty()) core::rewriteCompositionMediaPaths(temp, mapping);
    if (!temp.layers.empty() && !temp.layers[0].clips.empty() && temp.layers[0].clips[0])
        clip = *temp.layers[0].clips[0];
}

bool compileClipGraph(const core::Clip& clip, core::CompiledGraph& compiled,
                      std::string& error) {
    if (!clip.source.is_object()) {
        error = "Clip tidak memiliki source graph";
        return false;
    }
    core::NodeGraph graph;
    std::string parseError;
    const std::string sourceId = clip.source.value("id", std::string());
    if (sourceId == "rona_nodes") {
        const auto settingsIt = clip.source.find("settings");
        if (settingsIt == clip.source.end() || !settingsIt->is_object()) {
            error = "Source graph tidak memiliki settings";
            return false;
        }
        const auto graphIt = settingsIt->find("graph");
        if (graphIt == settingsIt->end()) {
            error = "Source graph tidak memiliki graph";
            return false;
        }
        if (graphIt->is_object()) {
            graph = core::NodeGraph::fromJson(*graphIt, &parseError);
        } else if (graphIt->is_string()) {
            const core::json parsed =
                core::json::parse(graphIt->get<std::string>(), nullptr, false);
            if (parsed.is_discarded()) {
                error = "JSON graph tidak valid";
                return false;
            }
            graph = core::NodeGraph::fromJson(parsed, &parseError);
        } else {
            error = "Format graph tidak dikenal";
            return false;
        }
    } else if (clip.clip_graph && core::clipHasSplitMediaGraph(clip) &&
               core::clipGraphUsesNodeVisuals(clip)) {
        graph = core::NodeGraph::fromJson(core::clipGraphNodeVisualJson(clip), &parseError);
    } else {
        error = "Freeze/Cook hanya untuk clip node graph visual (rona_nodes atau ClipGraph dengan node visual)";
        return false;
    }
    if (!parseError.empty()) {
        error = parseError;
        return false;
    }
    if (!core::compileNodeGraph(graph, compiled, &error)) return false;
    return true;
}

std::string describeFfmpegFailure(QProcess& process, const std::string& stderrText) {
    std::string message = stderrText;
    if (message.empty()) {
        message = "ffmpeg gagal meng-encode HAP (exit " +
                  std::to_string(process.exitCode()) + ")";
    }
    if (message.find("Unknown encoder") != std::string::npos ||
        message.find("Encoder not found") != std::string::npos) {
        message += "\nFFmpeg yang dipakai tidak memiliki encoder HAP (butuh build dengan libsnappy).";
    }
    return message;
}

bool compiledHasAudioOutput(const core::CompiledGraph& compiled) {
    for (const core::NodeGraphNode& node : compiled.graph.nodes) {
        if (node.type == "audio_output") return true;
    }
    return false;
}

bool writeRawF32(const std::string& path, const std::vector<float>& interleaved) {
    std::ofstream out(fs::u8path(path), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!interleaved.empty()) {
        out.write(reinterpret_cast<const char*>(interleaved.data()),
                  static_cast<std::streamsize>(interleaved.size() * sizeof(float)));
    }
    out.flush();
    return out.good();
}

bool renderNodeGraphAudio(const core::CompiledGraph& compiled, const core::Clip& clip,
                          const core::CookRecipe& recipe, int64_t totalSamples,
                          std::vector<float>& interleaved,
                          const std::atomic<bool>& cancelRequested, std::string& error) {
    if (totalSamples <= 0) return true;
    const size_t nodeCount = compiled.graph.nodes.size();
    std::vector<render::AudioNodeState> states(nodeCount);
    render::PreparedAudioPlan plan;
    render::prepareAudioPlan(compiled, 1, states, plan);
    if (!plan.hasAudioOutput) return true;
    const double bpm = recipe.bpm > 0.0 ? recipe.bpm : 120.0;
    constexpr int kBlock = 512;
    constexpr int kSampleRate = 48000;
    std::vector<float> left(kBlock, 0.0f), right(kBlock, 0.0f);
    for (int64_t offset = 0; offset < totalSamples; offset += kBlock) {
        if (cancelRequested.load(std::memory_order_relaxed)) return false;
        const int frames = static_cast<int>(std::min<int64_t>(kBlock, totalSamples - offset));
        const double time = static_cast<double>(offset) / static_cast<double>(kSampleRate);
        render::renderAudioBlock(compiled, 1, states, plan, time, bpm, 1.0,
                                 static_cast<size_t>(kSampleRate), static_cast<size_t>(frames),
                                 left, right, nullptr, &clip.midi_clip, false);
        for (int i = 0; i < frames; ++i) {
            const size_t dst = static_cast<size_t>(offset + i) * 2;
            interleaved[dst] += left[static_cast<size_t>(i)];
            interleaved[dst + 1] += right[static_cast<size_t>(i)];
        }
    }
    (void)error;
    return true;
}

bool renderLayerInstrumentAudio(const core::Clip& clip, const core::LayerInstrumentSpec& layerInstr,
                                const core::CookRecipe& recipe, int64_t totalSamples,
                                std::vector<float>& interleaved,
                                const std::atomic<bool>& cancelRequested, std::string& error) {
    if (totalSamples <= 0) return true;
    // Layer/clip instruments belong to the MIDI DAW foundation; keep them silent when
    // that foundation is disabled (same as the live runtime).
    if (!core::midiDawEnabled()) return true;
    render::LayerSynthEngine engine(48000, 512);
    std::vector<render::LayerTrackSpec> tracks;
    auto addTrack = [&](const core::LayerInstrumentSpec& spec, size_t voiceIndex,
                        bool clipInstrument) -> bool {
        if (!spec.active() || spec.kind.empty() || spec.kind == "none" ||
            spec.kind == "node" || spec.kind == "midi_out") {
            return true;
        }
        render::LayerTrackSpec tr;
        tr.layerIndex = 0;
        tr.voiceIndex = voiceIndex;
        tr.clipInstrument = clipInstrument;
        tr.instrument = spec;
        // Offline bake must stay deterministic: never emit external MIDI Out/Clock notes
        // while rendering a frozen clip.
        tr.instrument.midi_out_enabled = false;
        tr.instrument.midi_out_device.clear();
        tr.instrument.midi_out_channel = 0;
        tr.instrument.midi_out_offset_ms = 0.0f;
        if (spec.kind == "vst" || !spec.plugin_path.empty()) {
            if (spec.plugin_path.empty()) {
                error = "VST instrument tidak memiliki path plugin";
                return false;
            }
            std::string loadError;
            tr.vstInstrument = engine.acquireUiVstPlugin(
                "cook_inst_" + std::to_string(voiceIndex), spec.plugin_path, spec.state_b64,
                &loadError);
            if (!tr.vstInstrument || !tr.vstInstrument->valid()) {
                error = "Gagal memuat VST instrument untuk cook: " +
                        (loadError.empty() ? spec.plugin_path : loadError);
                return false;
            }
        }
        tr.activeClipId = clip.id != 0 ? clip.id : 1;
        tr.clipGeneration = 1;
        tr.midiClipRevision = 1;
        tr.midiClip = std::make_shared<core::MidiClipData>(clip.midi_clip);
        tr.playing = true;
        tr.volume = 1.0f;
        tr.pan = 0.0f;
        tr.receiveHardwareMidi = false;
        tr.publishPlayhead = false;
        tr.directOutputPair = -1;
        tracks.push_back(std::move(tr));
        return true;
    };

    core::LayerInstrumentSpec clipInstrument;
    const bool hasClipInstrument =
        core::clipGraphClipInstrument(clip, clipInstrument) && clipInstrument.active() &&
        clipInstrument.kind != "node" && clipInstrument.kind != "midi_out";
    if (hasClipInstrument && !addTrack(clipInstrument, 0, true)) return false;

    const bool layerInstrumentRouted =
        core::clipGraphMidiRoutesToLayer(clip) && layerInstr.active() &&
        layerInstr.kind != "node" && layerInstr.kind != "midi_out" &&
        !clip.midi_clip.notes.empty();
    if (layerInstrumentRouted && !addTrack(layerInstr, 1, false)) return false;
    if (tracks.empty()) return true;

    const double bpm = recipe.bpm > 0.0 ? recipe.bpm : 120.0;
    engine.setTracks(std::move(tracks), bpm);
    constexpr int kBlock = 512;
    std::vector<float> left(kBlock, 0.0f), right(kBlock, 0.0f);
    std::vector<std::pair<uint64_t, std::array<float, 3>>> fftScratch;
    for (int64_t offset = 0; offset < totalSamples; offset += kBlock) {
        if (cancelRequested.load(std::memory_order_relaxed)) return false;
        const int frames = static_cast<int>(std::min<int64_t>(kBlock, totalSamples - offset));
        std::fill(left.begin(), left.begin() + frames, 0.0f);
        std::fill(right.begin(), right.begin() + frames, 0.0f);
        const double beat =
            static_cast<double>(offset) / 48000.0 * bpm / 60.0;
        fftScratch.clear();
        engine.renderBlock(left.data(), right.data(), frames, 1.0f, fftScratch, nullptr, 0,
                           nullptr, 0, beat, false);
        for (int i = 0; i < frames; ++i) {
            const size_t dst = static_cast<size_t>(offset + i) * 2;
            interleaved[dst] += left[static_cast<size_t>(i)];
            interleaved[dst + 1] += right[static_cast<size_t>(i)];
        }
    }
    return true;
}

} // namespace

CookJob::CookJob(CookJobRequest request, QObject* parent)
    : QObject(parent), request_(std::move(request)), ownerThread_(QThread::currentThread()) {}

CookJob::~CookJob() {
    cancel();
    if (worker_.joinable()) worker_.join();
}

void CookJob::start() {
    if (started_.exchange(true)) return;
    ownerThread_ = QThread::currentThread();
    worker_ = std::thread([this] { run(); });
}

void CookJob::cancel() {
    cancelRequested_.store(true, std::memory_order_relaxed);
}

bool CookJob::running() const {
    return started_.load(std::memory_order_relaxed) &&
           !finished_.load(std::memory_order_relaxed);
}

void CookJob::reportProgress(int frame, int totalFrames, bool force) {
    if (!onProgress) return;
    const auto now = std::chrono::steady_clock::now();
    if (!force && hasLastProgress_) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - lastProgress_).count();
        if (elapsed < 100) return;
    }
    lastProgress_ = now;
    hasLastProgress_ = true;
    const double progress =
        totalFrames > 0 ? std::clamp(static_cast<double>(frame) / totalFrames, 0.0, 1.0) : 0.0;
    if (QThread::currentThread() == ownerThread_ || !ownerThread_) {
        if (onProgress) onProgress(frame, totalFrames, progress);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, frame, totalFrames, progress] {
            if (onProgress) onProgress(frame, totalFrames, progress);
        },
        Qt::QueuedConnection);
}

void CookJob::finish(bool ok, const std::string& error, const std::string& outputPath,
                     core::CookMeta meta) {
    if (finished_.exchange(true)) return;
    if (!onFinished) return;
    const std::string capturedError = error;
    const std::string capturedOutput = outputPath;
    const core::CookMeta capturedMeta = std::move(meta);
    if (QThread::currentThread() == ownerThread_ || !ownerThread_) {
        onFinished(ok, capturedError, capturedOutput, capturedMeta);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, ok, capturedError, capturedOutput, capturedMeta] {
            if (onFinished) onFinished(ok, capturedError, capturedOutput, capturedMeta);
        },
        Qt::QueuedConnection);
}

void CookJob::run() {
    const bool debug = std::getenv("RONA_COOK_DEBUG") != nullptr;
    const auto debugStart = std::chrono::steady_clock::now();
    auto debugLog = [&](const char* stage) {
        if (!debug) return;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - debugStart)
                            .count();
        std::fprintf(stderr, "rona-cook: %s +%lldms\n", stage,
                     static_cast<long long>(ms));
        std::fflush(stderr);
    };
    if (cancelRequested_.load(std::memory_order_relaxed)) {
        finish(false, "Dibatalkan", {}, {});
        return;
    }
    debugLog("start");

    const core::Clip& clip = request_.clip;
    const core::CookRecipe& recipe = request_.recipe;
    const int width = syntetika::media::alignHapDimension(recipe.width);
    const int height = syntetika::media::alignHapDimension(recipe.height);
    const int64_t totalFrames =
        core::cookFrameCount(recipe.length_ticks, recipe.bpm, recipe.fps);
    const double durationSecs =
        core::cookDurationSeconds(recipe.length_ticks, recipe.bpm);
    const int64_t totalAudioSamples =
        static_cast<int64_t>(std::llround(durationSecs * 48000.0));
    if (clip.id == 0) {
        finish(false, "Clip tidak memiliki id untuk cache cook", {}, {});
        return;
    }
    if (width <= 0 || height <= 0 || totalFrames <= 0) {
        finish(false, "Resep cook tidak valid (ukuran, fps, BPM, atau panjang siklus)", {}, {});
        return;
    }
    if (request_.cacheRoot.empty()) {
        finish(false, "Folder cache cook kosong", {}, {});
        return;
    }

    // Visual cooks always preserve transparency: FFmpeg's HAP encoder has an alpha-capable
    // variant (hap_alpha, DXT5+HapA) but no alpha-capable HAP Q variant. Legacy recipes
    // ("hapq"/"hap") are normalized to hap_alpha so Recook invalidates opaque old cooks.
    const std::string normalizedCodec = "hap_alpha";
    core::Clip resolvedClip = clip;
    resolveClipRelativeAssets(resolvedClip, request_.projectDir);
    const core::CookCapabilities caps =
        core::cookCapabilitiesForClip(resolvedClip, request_.layerInstrument);
    if (!caps.any()) {
        finish(false,
               "Freeze/Cook hanya untuk clip node graph visual atau clip ber-audio "
               "(node graph audio / MIDI + instrumen)",
               {}, {});
        return;
    }

    core::CookRecipe hashedRecipe = recipe;
    hashedRecipe.width = width;
    hashedRecipe.height = height;
    hashedRecipe.codec = normalizedCodec;
    if (hashedRecipe.audio_context_hash.empty() && caps.audio &&
        core::clipGraphMidiRoutesToLayer(resolvedClip) &&
        request_.layerInstrument.active() && request_.layerInstrument.kind != "node" &&
        request_.layerInstrument.kind != "midi_out" && !resolvedClip.midi_clip.notes.empty()) {
        hashedRecipe.audio_context_hash =
            core::cookAudioContextKey(request_.layerInstrument);
    }
    const std::string key = request_.cookKey.empty()
                                ? core::cookKeyFor(resolvedClip, hashedRecipe, request_.projectDir)
                                : request_.cookKey;
    const std::string outputPath =
        core::cookPathFor(request_.cacheRoot, request_.projectPath, clip.id, key);
    const std::string audioOutputPath =
        core::cookAudioPathFor(request_.cacheRoot, request_.projectPath, clip.id, key);
    const std::string tempPath = temporaryPathFor(outputPath);
    const std::string tempAudioPath = temporaryPathFor(audioOutputPath);

    auto fail = [&](const std::string& message) {
        QFile::remove(QString::fromStdString(tempPath));
        QFile::remove(QString::fromStdString(tempAudioPath));
        finish(false, message, {}, {});
    };

    // Compile the graph when the clip carries node-graph visuals or node-graph audio.
    // Audio-only MIDI clips may have no compilable visual graph; that is fine.
    core::CompiledGraph compiled;
    bool graphReady = false;
    if (caps.visual) {
        std::string compileError;
        graphReady = compileClipGraph(resolvedClip, compiled, compileError);
        if (!graphReady && !caps.audio) {
            fail(compileError);
            return;
        }
    }
    debugLog("graph compiled");

    const QString outputQ = QString::fromStdString(outputPath);
    const QFileInfo outputInfo(outputQ);
    if (!QDir().mkpath(outputInfo.absolutePath())) {
        fail("Folder cache cook tidak dapat dibuat");
        return;
    }
    {
        // Conservative preflight: HAPQ worst case ~1.1 byte/pixel/frame plus container
        // overhead and the raw f32 audio sidecar (8 bytes per stereo frame).
        std::error_code spaceEc;
        const fs::space_info spaceInfo =
            fs::space(outputInfo.absolutePath().toStdString(), spaceEc);
        if (!spaceEc) {
            const double bytesPerPixel = normalizedCodec == "hap" ? 0.55 : 1.1;
            uint64_t estimated =
                static_cast<uint64_t>(static_cast<double>(width) * height *
                                      static_cast<double>(totalFrames) * bytesPerPixel) +
                64ull * 1024ull * 1024ull;
            if (caps.audio && totalAudioSamples > 0) {
                estimated += static_cast<uint64_t>(totalAudioSamples) * 8ull +
                             1024ull * 1024ull;
            }
            if (spaceInfo.available < estimated) {
                fail("Ruang disk tidak cukup untuk cook: butuh ~" +
                     std::to_string(estimated / (1024ull * 1024ull)) +
                     " MB, tersedia ~" +
                     std::to_string(spaceInfo.available / (1024ull * 1024ull)) +
                     " MB. Kosongkan disk (minimal " +
                     std::to_string((estimated - spaceInfo.available) / (1024ull * 1024ull)) +
                     " MB lagi) lalu coba Recook lagi.");
                return;
            }
        }
    }

    // --- Audio bake (node graph audio + layer/clip instrument + VST) ---------------
    std::vector<float> audioInterleaved;
    bool audioSourceRendered = false;
    if (caps.audio && totalAudioSamples > 0) {
        audioInterleaved.assign(static_cast<size_t>(totalAudioSamples) * 2, 0.0f);
        const double bpm = hashedRecipe.bpm > 0.0 ? hashedRecipe.bpm : 120.0;
        if (graphReady && compiledHasAudioOutput(compiled)) {
            std::string audioError;
            if (!renderNodeGraphAudio(compiled, resolvedClip, hashedRecipe, totalAudioSamples,
                                      audioInterleaved, cancelRequested_, audioError)) {
                if (cancelRequested_.load(std::memory_order_relaxed)) {
                    QFile::remove(QString::fromStdString(tempAudioPath));
                    finish(false, "Dibatalkan", {}, {});
                    return;
                }
                fail(audioError.empty() ? "Gagal merender audio node graph" : audioError);
                return;
            }
            audioSourceRendered = true;
        }
        core::LayerInstrumentSpec clipInstrument;
        const bool hasClipInstrument =
            core::clipGraphClipInstrument(resolvedClip, clipInstrument) &&
            clipInstrument.active() && clipInstrument.kind != "node" &&
            clipInstrument.kind != "midi_out";
        const bool layerInstrumentRouted =
            core::clipGraphMidiRoutesToLayer(resolvedClip) &&
            request_.layerInstrument.active() && request_.layerInstrument.kind != "node" &&
            request_.layerInstrument.kind != "midi_out" &&
            !resolvedClip.midi_clip.notes.empty();
        if (hasClipInstrument || layerInstrumentRouted) {
            std::string audioError;
            if (!renderLayerInstrumentAudio(resolvedClip, request_.layerInstrument, hashedRecipe,
                                            totalAudioSamples, audioInterleaved,
                                            cancelRequested_, audioError)) {
                if (cancelRequested_.load(std::memory_order_relaxed)) {
                    QFile::remove(QString::fromStdString(tempAudioPath));
                    finish(false, "Dibatalkan", {}, {});
                    return;
                }
                fail(audioError.empty() ? "Gagal merender audio instrumen" : audioError);
                return;
            }
            audioSourceRendered = true;
        }
        (void)bpm;
        if (audioSourceRendered) {
            if (!writeRawF32(tempAudioPath, audioInterleaved)) {
                fail("Gagal menulis file audio cooked");
                return;
            }
            debugLog("audio rendered");
        }
    }

    // --- Visual bake (HAP/HAPQ via FFmpeg) -----------------------------------------
    bool visualOk = false;
    if (graphReady) {
        const QString ffmpeg = HapConvertJob::ffmpegExecutable();
        const double fps = hashedRecipe.fps > 0.0 ? hashedRecipe.fps : 60.0;
        render::NodeGraphFrameRenderer renderer;
        auto normalizeFrame = [&](QImage& image) {
            // Scale in premultiplied space (correct alpha edges), then hand FFmpeg straight
            // RGBA bytes for HAP Alpha encoding (the decoder outputs straight alpha).
            if (image.format() != QImage::Format_ARGB32_Premultiplied)
                image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            if (image.width() != width || image.height() != height)
                image = image.scaled(width, height, Qt::IgnoreAspectRatio,
                                     Qt::SmoothTransformation);
            image = image.convertToFormat(QImage::Format_RGBA8888);
        };
        QImage firstFrame;
        bool hasVisual = renderer.render(compiled, 1, 0.0, 0.0, width, height, firstFrame);
        if (hasVisual) normalizeFrame(firstFrame);
        if (!hasVisual) {
            if (!audioSourceRendered) {
                fail("Graph tidak menghasilkan output visual");
                return;
            }
            debugLog("no visual output, audio-only cook");
        } else {
            if (ffmpeg.isEmpty() || !QFileInfo::exists(ffmpeg)) {
                fail("ffmpeg tidak ditemukan di samping aplikasi Rona (atau set RONA_FFMPEG_PATH)");
                return;
            }
            QFile::remove(QString::fromStdString(tempPath));
            syntetika::media::RawHapEncodeOptions encode;
            encode.width = width;
            encode.height = height;
            encode.fps = fps;
            encode.preset = syntetika::media::HapPreset::HapAlpha;
            encode.threads = 2;
            const std::vector<std::string> rawArgs =
                syntetika::media::buildRawHapFfmpegArgs(encode, tempPath);
            QStringList args;
            args.reserve(static_cast<int>(rawArgs.size()));
            for (const std::string& arg : rawArgs) args.append(QString::fromStdString(arg));

            QProcess process;
            process.setProcessChannelMode(QProcess::SeparateChannels);
            process.start(ffmpeg, args);
            if (!process.waitForStarted(10000)) {
                fail("Gagal menjalankan ffmpeg");
                return;
            }
            debugLog("ffmpeg started");

            std::string stderrText;
            auto drainStderr = [&]() {
                const QByteArray chunk = process.readAllStandardError();
                if (chunk.isEmpty()) return;
                stderrText.append(chunk.constData(), static_cast<size_t>(chunk.size()));
                if (stderrText.size() > 64 * 1024)
                    stderrText = stderrText.substr(stderrText.size() - 32 * 1024);
            };
            auto writeFrame = [&](const QImage& image) -> bool {
                const int lineBytes = width * 4;
                bool writeOk = true;
                if (image.bytesPerLine() == lineBytes) {
                    if (process.write(reinterpret_cast<const char*>(image.constBits()),
                                      static_cast<qint64>(lineBytes) * height) < 0)
                        writeOk = false;
                } else {
                    for (int y = 0; y < height && writeOk; ++y) {
                        if (process.write(
                                reinterpret_cast<const char*>(image.constScanLine(y)),
                                lineBytes) < 0)
                            writeOk = false;
                    }
                }
                return writeOk;
            };

            std::string failure;
            bool aborted = false;
            if (!writeFrame(firstFrame) || process.state() == QProcess::NotRunning) {
                drainStderr();
                failure = "ffmpeg berhenti saat encoding";
            }
            for (int64_t frame = 1; frame < totalFrames && failure.empty() && !aborted;
                 ++frame) {
                if (cancelRequested_.load(std::memory_order_relaxed)) {
                    aborted = true;
                    break;
                }
                const double time = static_cast<double>(frame) / fps;
                const double beat = time * hashedRecipe.bpm / 60.0;
                QImage image;
                if (!renderer.render(compiled, 1, time, beat, width, height, image)) {
                    failure = "Graph tidak menghasilkan output visual";
                    break;
                }
                normalizeFrame(image);
                if (!writeFrame(image) || process.state() == QProcess::NotRunning) {
                    drainStderr();
                    failure = "ffmpeg berhenti saat encoding";
                    break;
                }
                while (process.bytesToWrite() > 8 * 1024 * 1024 &&
                       process.state() != QProcess::NotRunning) {
                    if (cancelRequested_.load(std::memory_order_relaxed)) {
                        aborted = true;
                        break;
                    }
                    process.waitForBytesWritten(100);
                    drainStderr();
                }
                if (aborted) break;
                if (process.state() == QProcess::NotRunning) {
                    drainStderr();
                    failure = "ffmpeg berhenti saat encoding";
                    break;
                }
                if (frame == 1 || frame + 1 == totalFrames)
                    debugLog(frame == 1 ? "first frames rendered" : "last frame rendered");
                reportProgress(static_cast<int>(frame + 1), static_cast<int>(totalFrames));
            }

            if (aborted || cancelRequested_.load(std::memory_order_relaxed)) {
                process.kill();
                process.waitForFinished(2000);
                QFile::remove(QString::fromStdString(tempPath));
                QFile::remove(QString::fromStdString(tempAudioPath));
                finish(false, "Dibatalkan", {}, {});
                return;
            }
            if (!failure.empty()) {
                process.kill();
                process.waitForFinished(2000);
                drainStderr();
                if (stderrText.find("No space left on device") != std::string::npos ||
                    failure.find("No space left on device") != std::string::npos) {
                    std::error_code spaceEc;
                    const fs::space_info spaceInfo =
                        fs::space(outputInfo.absolutePath().toStdString(), spaceEc);
                    failure = "Ruang disk penuh saat menulis file cooked.";
                    if (!spaceEc) {
                        failure += " Tersedia ~" +
                                   std::to_string(spaceInfo.available /
                                                  (1024ull * 1024ull)) +
                                   " MB.";
                    }
                    failure += " Kosongkan disk lalu klik Recook.";
                } else if (!stderrText.empty()) {
                    failure += ": " + stderrText;
                }
                fail(failure);
                return;
            }

            process.closeWriteChannel();
            debugLog("frames written, closing ffmpeg stdin");
            bool canceledWhileFinishing = false;
            while (process.state() != QProcess::NotRunning) {
                if (cancelRequested_.load(std::memory_order_relaxed)) {
                    canceledWhileFinishing = true;
                    process.kill();
                }
                process.waitForFinished(100);
                drainStderr();
            }
            if (canceledWhileFinishing ||
                cancelRequested_.load(std::memory_order_relaxed)) {
                QFile::remove(QString::fromStdString(tempPath));
                QFile::remove(QString::fromStdString(tempAudioPath));
                finish(false, "Dibatalkan", {}, {});
                return;
            }
            if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                const std::string message = describeFfmpegFailure(process, stderrText);
                fail(message);
                return;
            }
            if (!QFile::exists(QString::fromStdString(tempPath))) {
                fail("ffmpeg selesai tetapi file cooked tidak ditemukan");
                return;
            }
            if (QFile::exists(outputQ) && !QFile::remove(outputQ)) {
                fail("File cooked lama tidak dapat ditimpa");
                return;
            }
            if (!QFile::rename(QString::fromStdString(tempPath), outputQ)) {
                fail("Gagal memindahkan file cooked ke cache");
                return;
            }
            visualOk = true;
        }
    }

    // --- Finalize audio sidecar ----------------------------------------------------
    if (cancelRequested_.load(std::memory_order_relaxed)) {
        QFile::remove(QString::fromStdString(tempPath));
        QFile::remove(QString::fromStdString(tempAudioPath));
        finish(false, "Dibatalkan", {}, {});
        return;
    }
    bool audioOk = false;
    std::string audioFinalName;
    QString audioOutQ = QString::fromStdString(audioOutputPath);
    if (audioSourceRendered) {
        auto placeAudio = [&](const std::string& name, QString& outPath) -> bool {
            const QString target = QDir(outputInfo.absolutePath())
                                       .filePath(QString::fromStdString(name));
            if (QFile::exists(target) && !QFile::remove(target)) return false;
            if (!QFile::rename(QString::fromStdString(tempAudioPath), target))
                return false;
            outPath = target;
            return true;
        };
        std::string audioName = core::cookAudioFileName(clip.id, key);
        if (!placeAudio(audioName, audioOutQ)) {
            // The previous same-key sidecar may still be memory-mapped by the live
            // AudioEngine on Windows; write a unique generation name instead of failing
            // the recook (the old entry is evicted from the decoded cache separately).
            const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count();
            bool placed = false;
            for (int attempt = 0; attempt < 4 && !placed; ++attempt) {
                audioName = core::cookAudioFileName(
                    clip.id, key + "-" + std::to_string(stamp) + "-" +
                                 std::to_string(attempt));
                placed = placeAudio(audioName, audioOutQ);
            }
            if (!placed) {
                fail("Gagal memindahkan file audio cooked ke cache");
                return;
            }
        }
        audioFinalName = audioName;
        audioOk = true;
    }
    if (!visualOk && !audioOk) {
        fail("Cook tidak menghasilkan visual maupun audio");
        return;
    }

    core::CookMeta meta;
    meta.enabled = true;
    meta.cook_key = key;
    meta.file = visualOk ? core::cookFileName(clip.id, key) : std::string();
    meta.width = width;
    meta.height = height;
    meta.fps = hashedRecipe.fps;
    meta.frames = visualOk ? totalFrames : 0;
    meta.duration_secs = durationSecs;
    meta.length_ticks = hashedRecipe.length_ticks;
    meta.baked_bpm = hashedRecipe.bpm;
    meta.codec = normalizedCodec;
    meta.created_at = isoNowUtc();
    meta.loop = true;
    meta.has_audio = audioOk;
    meta.audio_file = audioOk ? audioFinalName : std::string();
    meta.audio_frames = audioOk ? totalAudioSamples : 0;
    meta.audio_sample_rate = audioOk ? 48000 : 0;
    meta.audio_context_hash = hashedRecipe.audio_context_hash;
    debugLog("cook finalized");
    reportProgress(static_cast<int>(totalFrames), static_cast<int>(totalFrames), true);
    const std::string finishedPath =
        visualOk ? outputPath : (audioOk ? audioOutQ.toStdString() : outputPath);
    finish(true, {}, finishedPath, std::move(meta));
}

} // namespace rona::media
