#include <QApplication>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QIcon>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <QDir>

#include "rona/platform/obs_host.h"
#include "rona/domain/platform_sources.h"
#include "rona/platform/paths.h"
#include "rona/platform/mcp_server.h"
#include "rona/platform/preferences.h"
#include "rona/platform/spout_sender.h"
#include "rona/platform/update_checker.h"
#if defined(RONA_HAVE_DISPLAY)
#include "stage_mapping/source.h"
#endif
#include "rona/platform/update_installer.h"
#include "rona/platform/addon_manager.h"
#include "extensions/source/source_size.h"
#include "media/audio_pcm.h"
#include "media/cook_job.h"
#include "media/hap_convert.h"
#include "nodes/core/node_graph.h"
#include "rona/domain/cook.h"
#include "rona/domain/model.h"
#include "rona/project/project.h"
#include "rona/engine/audio_engine.h"
#include "rona/engine/composition_source.h"
#include "syntetika/media/hap_transcode.h"
#include "rona/ui/main_window.h"
#include "rona/ui/splash_screen.h"
#include "rona/ui/theme.h"
#include "rona/ui/theme_editor_dialog.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <miniz.h>
#endif

namespace {

/// Minimal crash log: one append-only file under the active cache dir. Crash handlers
/// avoid Qt/allocations and only use stdio/time so they still work after heap corruption.
std::string g_crashLogPath;

void writeCrashLine(const char* kind, unsigned long code, void* address) {
    if (g_crashLogPath.empty()) return;
    std::FILE* file = std::fopen(g_crashLogPath.c_str(), "ab");
    if (!file) return;
    const std::time_t now = std::time(nullptr);
    char stamp[64] = "unknown-time";
    if (const std::tm* tm = std::localtime(&now))
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm);
    std::fprintf(file, "%s %s code=0x%08lX address=%p\n", stamp, kind, code, address);
    std::fflush(file);
    std::fclose(file);
}

void appendCrashLogMessage(const char* message) {
    if (g_crashLogPath.empty()) return;
    std::FILE* file = std::fopen(g_crashLogPath.c_str(), "ab");
    if (!file) return;
    const std::time_t now = std::time(nullptr);
    char stamp[64] = "unknown-time";
    if (const std::tm* tm = std::localtime(&now))
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm);
    std::fprintf(file, "%s %s\n", stamp, message);
    std::fflush(file);
    std::fclose(file);
}

void crashSignalHandler(int sig) {
    writeCrashLine("signal", static_cast<unsigned long>(sig), nullptr);
    std::_Exit(128 + sig);
}

#if defined(_WIN32)
LONG WINAPI crashExceptionFilter(EXCEPTION_POINTERS* info) {
    unsigned long code = 0;
    void* address = nullptr;
    if (info && info->ExceptionRecord) {
        code = static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode);
        address = info->ExceptionRecord->ExceptionAddress;
    }
    writeCrashLine("unhandled-exception", code, address);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

struct CrashLogSession {
    ~CrashLogSession() { appendCrashLogMessage("session end"); }
};

void initCrashLog() {
    const QString logDir = rona::Paths::cacheDir() + QStringLiteral("/logs");
    QDir().mkpath(logDir);
    g_crashLogPath = (logDir + QStringLiteral("/crash.log")).toStdString();
    std::signal(SIGSEGV, crashSignalHandler);
    std::signal(SIGILL, crashSignalHandler);
    std::signal(SIGFPE, crashSignalHandler);
    std::signal(SIGABRT, crashSignalHandler);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(crashExceptionFilter);
#endif
    const std::string header = std::string("session start version=") + RONA_VERSION +
                               " commit=" + RONA_GIT_COMMIT;
    appendCrashLogMessage(header.c_str());
}

/// Offline end-to-end cook check: renders a tiny default node graph to HAP through
/// CookJob and exits. Used to verify the offline renderer + FFmpeg pipe without UI.
int runCookSmoke(QApplication& app) {
    QString baseDir = qEnvironmentVariable("RONA_COOK_SMOKE").trimmed();
    if (baseDir.isEmpty() || baseDir == QStringLiteral("1"))
        baseDir = QDir(QDir::tempPath()).filePath(QStringLiteral("rona-cook-smoke"));
    QDir(baseDir).removeRecursively();
    QDir().mkpath(baseDir);

    rona::core::Clip clip;
    clip.id = 9001;
    clip.name = QStringLiteral("Cook Smoke").toStdString();
    // Transparent graph (a Shape circle over an empty canvas): verifies that both the cook
    // renderer and the HAP Alpha encoder keep the alpha channel instead of a black matte.
    rona::core::NodeGraph graph;
    {
        rona::core::NodeGraphNode shape;
        shape.id = 1;
        shape.type = "shape";
        shape.x = 80.0f;
        shape.y = 80.0f;
        if (const rona::core::NodeTypeSpec* spec = rona::core::findNodeType("shape"))
            shape.params = rona::core::defaultParams(*spec);
        if (!shape.params.is_object()) shape.params = rona::core::json::object();
        shape.params["shape"] = "circle";
        shape.params["color"] = "#80FFD2";
        shape.params["size"] = 0.5f;
        rona::core::NodeGraphNode output;
        output.id = 2;
        output.type = "output";
        output.x = 360.0f;
        output.y = 80.0f;
        if (const rona::core::NodeTypeSpec* spec = rona::core::findNodeType("output"))
            output.params = rona::core::defaultParams(*spec);
        graph.nodes = {shape, output};
        graph.cables = {rona::core::NodeGraphCable{1, "out", 2, "in"}};
    }
    clip.source = rona::core::json{
        {"id", "rona_nodes"},
        {"type", "obs"},
        {"settings",
         {{"graph", graph.toJson()},
          {"width", 320},
          {"height", 180},
          {"bpm", 120.0},
          {"speed_percent", 100}}}};
    // Normalize exactly like project load does so the saved test project round-trips to
    // the same cook key.
    rona::core::ensureClipTransformNode(clip);
    rona::core::applyCanvasSize(clip, 320, 180);

    rona::media::CookJobRequest request;
    request.clip = clip;
    request.recipe.width = 320;
    request.recipe.height = 180;
    request.recipe.fps = 30.0;
    request.recipe.bpm = 120.0;
    request.recipe.length_ticks = rona::core::kTimelinePpq; // 1 beat = 0.5 s = 15 frames
    request.recipe.codec = "hapq";
    request.cacheRoot = QDir(baseDir).filePath(QStringLiteral("cache")).toStdString();
    request.projectPath = QDir(baseDir).filePath(QStringLiteral("smoke.rona")).toStdString();
    request.projectDir = baseDir.toStdString();
    const std::string smokeProjectPath = request.projectPath;

    rona::media::CookJob job(std::move(request), &app);
    QEventLoop loop;
    bool finished = false;
    bool ok = false;
    bool hap = false;
    bool alphaOk = false;
    int cornerAlpha = -1;
    int centerAlpha = -1;
    int frames = 0;
    std::string error;
    std::string output;
    rona::core::CookMeta meta;
    job.onProgress = [](int, int, double) {};
    job.onFinished = [&](bool success, const std::string& message, const std::string& path,
                         const rona::core::CookMeta& cookedMeta) {
        ok = success;
        error = message;
        output = path;
        meta = cookedMeta;
        finished = true;
        loop.quit();
    };
    job.start();
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!finished) {
        job.cancel();
        error = "timeout";
    }
    if (ok && !output.empty()) {
        hap = syntetika::media::isHapMovieFile(output);
        frames = static_cast<int>(meta.frames);
        // Decode the first frame back to RGBA and check the transparent corner vs opaque
        // circle centre. A black-matte/opaque HAP output fails here.
        const QString ffmpeg = rona::media::HapConvertJob::ffmpegExecutable();
        if (!ffmpeg.isEmpty() && QFileInfo::exists(ffmpeg)) {
            QProcess decode;
            decode.start(ffmpeg, QStringList{QStringLiteral("-hide_banner"),
                                             QStringLiteral("-loglevel"), QStringLiteral("error"),
                                             QStringLiteral("-i"),
                                             QString::fromStdString(output),
                                             QStringLiteral("-frames:v"), QStringLiteral("1"),
                                             QStringLiteral("-f"), QStringLiteral("rawvideo"),
                                             QStringLiteral("-pix_fmt"), QStringLiteral("rgba"),
                                             QStringLiteral("-")});
            if (decode.waitForStarted(10000) && decode.waitForFinished(30000) &&
                decode.exitStatus() == QProcess::NormalExit && decode.exitCode() == 0) {
                const QByteArray raw = decode.readAllStandardOutput();
                const int w = static_cast<int>(meta.width);
                const int h = static_cast<int>(meta.height);
                if (w > 0 && h > 0 && raw.size() >= w * h * 4) {
                    const auto* px = reinterpret_cast<const unsigned char*>(raw.constData());
                    cornerAlpha = px[3];
                    centerAlpha = px[(static_cast<size_t>(h / 2) * w + w / 2) * 4 + 3];
                    alphaOk = cornerAlpha == 0 && centerAlpha >= 200;
                }
            }
        }
    }
    if (ok && qEnvironmentVariableIsSet("RONA_COOK_SMOKE_WRITE_PROJECT")) {
        rona::core::Composition comp = rona::core::Composition::create_default();
        comp.width = 320;
        comp.height = 180;
        clip.cook = meta;
        comp.layers[0].clips[0] = clip;
        const auto saved = rona::core::saveProject(smokeProjectPath, comp);
        std::fprintf(stderr, "rona-cook: wrote smoke project %s ok=%d\n",
                     smokeProjectPath.c_str(), saved.ok ? 1 : 0);
    }
    std::printf("rona: cook smoke ok=%d hap=%d alpha=%d corner_a=%d center_a=%d frames=%d "
                "width=%d height=%d output=%s%s%s\n",
                ok ? 1 : 0, hap ? 1 : 0, alphaOk ? 1 : 0, cornerAlpha, centerAlpha, frames,
                meta.width, meta.height, output.empty() ? "-" : output.c_str(),
                error.empty() ? "" : " error=", error.empty() ? "" : error.c_str());
    std::fflush(stdout);
    return (ok && hap && alphaOk && frames == 15) ? 0 : 1;
}

/// Offline audio-only cook check: a pure MIDI clip rendered through the built-in
/// instrument into the cooked f32 sidecar. Verifies metadata, key and non-silent PCM.
int runCookAudioSmoke(QApplication& app) {
    namespace fs = std::filesystem;
    // Smoke test must not depend on the user's machine-local MIDI DAW preference.
    rona::core::setMidiDawEnabled(true);
    QString baseDir = qEnvironmentVariable("RONA_COOK_AUDIO_SMOKE").trimmed();
    if (baseDir.isEmpty() || baseDir == QStringLiteral("1"))
        baseDir = QDir(QDir::tempPath()).filePath(QStringLiteral("rona-cook-audio-smoke"));
    QDir(baseDir).removeRecursively();
    QDir().mkpath(baseDir);

    rona::core::Clip clip;
    clip.id = 9101;
    clip.name = "Audio Cook Smoke";
    clip.source = rona::core::makePureMidiClipSource();
    clip.midi_clip.length_beats = 2.0f;
    rona::core::MidiClipNote note;
    note.pitch = 60;
    note.start = 0.0;
    note.length = 0.75;
    note.velocity = 0.9f;
    clip.midi_clip.notes.push_back(note);
    note.pitch = 64;
    note.start = 0.5;
    clip.midi_clip.notes.push_back(note);

    rona::core::LayerInstrumentSpec inst;
    inst.kind = "poly_synth";

    rona::media::CookJobRequest request;
    request.clip = clip;
    request.layerInstrument = inst;
    request.recipe.width = 320;
    request.recipe.height = 180;
    request.recipe.fps = 30.0;
    request.recipe.bpm = 120.0;
    request.recipe.length_ticks = 2 * rona::core::kTimelinePpq; // 1.0 s @ 120 BPM
    request.recipe.codec = "hapq";
    const std::string cacheRoot = QDir(baseDir).filePath("cache").toStdString();
    const std::string projectPath = QDir(baseDir).filePath("audio.rona").toStdString();
    const std::string projectDir = baseDir.toStdString();
    request.cacheRoot = cacheRoot;
    request.projectPath = projectPath;
    request.projectDir = projectDir;
    const rona::core::CookRecipe recipeTemplate = request.recipe;

    rona::media::CookJob job(std::move(request), &app);
    QEventLoop loop;
    bool finished = false;
    bool ok = false;
    std::string error;
    std::string output;
    rona::core::CookMeta meta;
    job.onFinished = [&](bool success, const std::string& message, const std::string& path,
                         const rona::core::CookMeta& cookedMeta) {
        ok = success;
        error = message;
        output = path;
        meta = cookedMeta;
        finished = true;
        loop.quit();
    };
    job.start();
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!finished) {
        job.cancel();
        error = "timeout";
    }

    bool fileOk = false;
    bool nonSilent = false;
    bool keyOk = false;
    int64_t fileFrames = 0;
    if (ok && meta.has_audio && meta.audio_frames > 0) {
        std::error_code ec;
        const fs::path audioPath = fs::path(rona::core::cookDirectory(cacheRoot, projectPath)) /
                                   meta.audio_file;
        if (fs::is_regular_file(audioPath, ec) &&
            fs::file_size(audioPath, ec) ==
                static_cast<uintmax_t>(meta.audio_frames) * 8u) {
            fileOk = true;
            fileFrames = meta.audio_frames;
            std::ifstream in(audioPath, std::ios::binary);
            std::vector<float> samples(static_cast<size_t>(meta.audio_frames) * 2);
            in.read(reinterpret_cast<char*>(samples.data()),
                    static_cast<std::streamsize>(samples.size() * sizeof(float)));
            float peak = 0.0f;
            for (float v : samples) peak = std::max(peak, std::fabs(v));
            nonSilent = peak > 0.001f;
        }
        const rona::core::CookRecipe recipe = rona::core::cookRecipeFromMeta(meta);
        keyOk = rona::core::cookKeyFor(clip, recipe, projectDir) == meta.cook_key &&
                recipe.audio_context_hash == meta.audio_context_hash;
    }
    const bool audioOnly = meta.file.empty();

    // Recook the same audio-only clip while the previous sidecar is still memory-mapped
    // (simulates the live AudioEngine cache holding the old .f32 on Windows).
    bool recookOk = false;
    bool recookPcm = false;
    bool recookKey = false;
    if (ok && meta.has_audio && fileOk) {
        const fs::path oldPath =
            fs::path(rona::core::cookDirectory(cacheRoot, projectPath)) / meta.audio_file;
        auto pinned = rona::media::PcmClip::open(oldPath.string());
        rona::media::CookJobRequest again;
        again.clip = clip;
        again.layerInstrument = inst;
        again.recipe = recipeTemplate;
        again.cacheRoot = cacheRoot;
        again.projectPath = projectPath;
        again.projectDir = projectDir;
        rona::media::CookJob jobAgain(std::move(again), &app);
        QEventLoop loopAgain;
        bool finishedAgain = false;
        bool successAgain = false;
        std::string errorAgain;
        rona::core::CookMeta metaAgain;
        jobAgain.onFinished = [&](bool success, const std::string& message, const std::string&,
                                  const rona::core::CookMeta& cooked) {
            successAgain = success;
            errorAgain = message;
            metaAgain = cooked;
            finishedAgain = true;
            loopAgain.quit();
        };
        jobAgain.start();
        QTimer::singleShot(120000, &loopAgain, &QEventLoop::quit);
        loopAgain.exec();
        if (!finishedAgain) {
            jobAgain.cancel();
            errorAgain = "timeout";
        }
        if (successAgain && metaAgain.has_audio && metaAgain.audio_frames > 0) {
            std::error_code ec;
            const fs::path newPath =
                fs::path(rona::core::cookDirectory(cacheRoot, projectPath)) / metaAgain.audio_file;
            if (fs::is_regular_file(newPath, ec) &&
                fs::file_size(newPath, ec) ==
                    static_cast<uintmax_t>(metaAgain.audio_frames) * 8u) {
                std::ifstream in(newPath, std::ios::binary);
                std::vector<float> samples(static_cast<size_t>(metaAgain.audio_frames) * 2);
                in.read(reinterpret_cast<char*>(samples.data()),
                        static_cast<std::streamsize>(samples.size() * sizeof(float)));
                float peak = 0.0f;
                for (float v : samples) peak = std::max(peak, std::fabs(v));
                recookPcm = peak > 0.001f;
            }
            const rona::core::CookRecipe recookRecipe =
                rona::core::cookRecipeFromMeta(metaAgain);
            recookKey =
                rona::core::cookKeyFor(clip, recookRecipe, projectDir) == metaAgain.cook_key;
            recookOk = recookPcm && recookKey;
        }
        pinned.reset();
        if (!successAgain) error += " | recook: " + errorAgain;
    }

    // Third check: rona_nodes audio graph (oscillator -> audio_output), which also
    // exercises the visual-render fallback when the graph has no visual output.
    bool graphAudioOk = false;
    bool graphAudioOnly = false;
    int graphFileOk = 0;
    int graphPcmOk = 0;
    if (ok) {
        rona::core::Clip gclip;
        gclip.id = 9102;
        gclip.name = "Graph Audio Cook Smoke";
        rona::core::NodeGraph graph;
        rona::core::NodeGraphNode osc;
        osc.id = 1;
        osc.type = "oscillator";
        osc.params = rona::core::json{{"freq", 330.0f}, {"gain", 0.5f}};
        rona::core::NodeGraphNode out;
        out.id = 2;
        out.type = "audio_output";
        graph.nodes = {osc, out};
        graph.cables = {rona::core::NodeGraphCable{1, "out", 2, "in"}};
        gclip.source = rona::core::json{{"id", "rona_nodes"},
                                        {"type", "obs"},
                                        {"settings", {{"graph", graph.toJson()}}}};
        rona::media::CookJobRequest req2;
        req2.clip = gclip;
        req2.recipe = request.recipe;
        req2.cacheRoot = cacheRoot;
        req2.projectPath = projectPath;
        req2.projectDir = projectDir;
        rona::media::CookJob job2(std::move(req2), &app);
        QEventLoop loop2;
        bool finished2 = false;
        bool ok2 = false;
        std::string error2;
        rona::core::CookMeta meta2;
        job2.onFinished = [&](bool success, const std::string& message, const std::string&,
                              const rona::core::CookMeta& cooked) {
            ok2 = success;
            error2 = message;
            meta2 = cooked;
            finished2 = true;
            loop2.quit();
        };
        job2.start();
        QTimer::singleShot(120000, &loop2, &QEventLoop::quit);
        loop2.exec();
        if (!finished2) {
            job2.cancel();
            error2 = "timeout";
        }
        if (ok2 && meta2.has_audio && meta2.audio_frames > 0) {
            std::error_code ec;
            const fs::path audioPath =
                fs::path(rona::core::cookDirectory(cacheRoot, projectPath)) / meta2.audio_file;
            if (fs::is_regular_file(audioPath, ec) &&
                fs::file_size(audioPath, ec) ==
                    static_cast<uintmax_t>(meta2.audio_frames) * 8u) {
                graphFileOk = 1;
                std::ifstream in(audioPath, std::ios::binary);
                std::vector<float> samples(static_cast<size_t>(meta2.audio_frames) * 2);
                in.read(reinterpret_cast<char*>(samples.data()),
                        static_cast<std::streamsize>(samples.size() * sizeof(float)));
                float peak = 0.0f;
                for (float v : samples) peak = std::max(peak, std::fabs(v));
                graphPcmOk = peak > 0.001f ? 1 : 0;
            }
            const rona::core::CookRecipe r2 = rona::core::cookRecipeFromMeta(meta2);
            graphAudioOk = rona::core::cookKeyFor(gclip, r2, projectDir) == meta2.cook_key;
            graphAudioOnly = meta2.file.empty();
        }
        if (!ok2) error += " | graph: " + error2;
    }

    std::printf("rona: cook audio smoke ok=%d audio=%d frames=%lld file=%d pcm=%d key=%d "
                "audio_only=%d recook=%d graph_audio=%d graph_file=%d graph_pcm=%d "
                "graph_only=%d output=%s%s%s\n",
                ok ? 1 : 0, meta.has_audio ? 1 : 0, static_cast<long long>(fileFrames),
                fileOk ? 1 : 0, nonSilent ? 1 : 0, keyOk ? 1 : 0, audioOnly ? 1 : 0,
                recookOk ? 1 : 0, graphAudioOk ? 1 : 0, graphFileOk, graphPcmOk,
                graphAudioOnly ? 1 : 0, output.empty() ? "-" : output.c_str(),
                error.empty() ? "" : " error=", error.empty() ? "" : error.c_str());
    std::fflush(stdout);
    return (ok && meta.has_audio && fileOk && nonSilent && keyOk && audioOnly && recookOk &&
            graphAudioOk && graphFileOk && graphPcmOk) ? 0 : 1;
}

/// Headless custom-theme persistence check (uses the process APPDATA/settings dir, so a
/// temporary APPDATA keeps the real user themes.json untouched).
int runThemeSmoke() {
    const QString baseId = QStringLiteral("resolume_arena");
    std::map<std::string, QString> colors;
    for (const rona::ui::ThemeColorRole& role : rona::ui::themeColorRoles()) {
        const QColor c = rona::ui::themeRoleColor(baseId, role.key);
        if (c.isValid()) colors[role.key] = c.name();
    }
    colors["accent"] = QStringLiteral("#112233");
    colors["text"] = QStringLiteral("#F0F0F0");
    QString error;
    const QString id = rona::ui::saveCustomTheme(QString(), QStringLiteral("Smoke Theme"),
                                                 baseId, colors, &error);
    bool ok = !id.isEmpty() && rona::ui::isCustomTheme(id) &&
              rona::ui::themeRoleColor(id, "accent") == QColor(QStringLiteral("#112233"));
    bool listed = false;
    if (!id.isEmpty()) {
        for (const rona::ui::ThemeInfo& info : rona::ui::availableThemes()) {
            if (id == QLatin1String(info.id) && QLatin1String(info.name) == QStringLiteral("Smoke Theme"))
                listed = true;
        }
    }
    ok = ok && listed;
    QString storedName;
    QString storedBase;
    std::map<std::string, QString> storedColors;
    ok = ok && rona::ui::customThemeDefinition(id, storedName, storedBase, storedColors) &&
         storedName == QStringLiteral("Smoke Theme") &&
         storedBase == baseId &&
         storedColors.count("accent") && storedColors["accent"] == QStringLiteral("#112233");
    rona::ui::setTheme(id);
    ok = ok && rona::ui::currentThemeId() == id &&
         rona::ui::token("accent") == QColor(QStringLiteral("#112233"));

    colors["accent"] = QStringLiteral("#445566");
    error.clear();
    const QString updated = rona::ui::saveCustomTheme(
        id, QStringLiteral("Smoke Theme 2"), baseId, colors, &error);
    ok = ok && updated == id && rona::ui::themeRoleColor(id, "accent") ==
                                      QColor(QStringLiteral("#445566"));
    bool updatedListed = false;
    for (const rona::ui::ThemeInfo& info : rona::ui::availableThemes()) {
        if (id == QLatin1String(info.id) &&
            QLatin1String(info.name) == QStringLiteral("Smoke Theme 2")) {
            updatedListed = true;
        }
    }
    ok = ok && updatedListed;
    const QString file = QString::fromStdString(rona::Paths::settingsDir().toStdString()) +
                         QStringLiteral("/themes.json");
    ok = ok && QFile::exists(file);

    error.clear();
    const bool builtinDelete = rona::ui::deleteCustomTheme(QStringLiteral("rona_monochrome"), &error);
    ok = ok && !builtinDelete;
    error.clear();
    const bool deleted = rona::ui::deleteCustomTheme(id, &error);
    ok = ok && deleted && !rona::ui::isCustomTheme(id) &&
         rona::ui::currentThemeId() == QStringLiteral("rona_monochrome");
    rona::ui::setTheme(QStringLiteral("rona_monochrome"));
    std::printf("rona: theme smoke ok=%d id=%s error=%s\n", ok ? 1 : 0, id.toUtf8().constData(),
                error.isEmpty() ? "" : error.toUtf8().constData());
    std::fflush(stdout);
    return ok ? 0 : 1;
}

/// Add-on Manager smoke: loads the bundled catalog, installs the selected add-on
/// (RONA_ADDON_SMOKE_ID, default p0rt4l) through download -> SHA-256 -> extract, verifies
/// the installed folder, then uninstalls unless RONA_ADDON_SMOKE_KEEP=1. Uses file://
/// catalogs for offline CI; the same path handles HTTPS when the catalog uses GitHub URLs.
int runAddonSmoke(QApplication& app) {
    Q_UNUSED(app);
    rona::platform::AddonManager manager;
    manager.loadCatalog();
    const QString wanted =
        qEnvironmentVariable("RONA_ADDON_SMOKE_ID", QStringLiteral("p0rt4l"));
    bool found = false;
    for (const auto& item : manager.entries())
        if (item.id == wanted) found = true;
    if (!found) {
        std::printf("rona: addon smoke ok=0 id=%s error=not-in-catalog\n",
                    wanted.toUtf8().constData());
        std::fflush(stdout);
        return 1;
    }
    QString lastMessage;
    QObject::connect(&manager, &rona::platform::AddonManager::progress, &manager,
                     [&](const QString&, int, const QString& message) {
                         lastMessage = message;
                         std::printf("rona: addon smoke progress %s\n",
                                     message.toUtf8().constData());
                         std::fflush(stdout);
                     });
    manager.install(wanted);
    QElapsedTimer timer;
    timer.start();
    while (manager.entry(wanted).busy && timer.elapsed() < 180000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto view = manager.entry(wanted);
    bool ok = view.installed && view.error.isEmpty();
    const bool executable = view.executableFound;
    const QString installPath = view.installedPath;
    QString error = view.error;
    const bool keep = qEnvironmentVariableIsSet("RONA_ADDON_SMOKE_KEEP");
    if (ok && !keep) {
        manager.uninstall(wanted);
        view = manager.entry(wanted);
        if (view.installed) {
            ok = false;
            error = QStringLiteral("uninstall gagal");
        } else if (QDir(installPath).exists()) {
            ok = false;
            error = QStringLiteral("folder add-on masih tersisa setelah uninstall");
        }
    }
    std::printf("rona: addon smoke ok=%d id=%s installed=%d executable=%d kept=%d error=%s\n",
                ok ? 1 : 0, wanted.toUtf8().constData(), view.installed ? 1 : 0,
                executable ? 1 : 0, keep ? 1 : 0,
                error.isEmpty() ? "" : error.toUtf8().constData());
    if (!ok)
        std::printf("rona: addon smoke last message=%s\n", lastMessage.toUtf8().constData());
    std::fflush(stdout);
    return ok ? 0 : 1;
}

/// Phase 2 in-app updater smoke: builds a fake platform package ZIP + .sha256, serves it
/// through file:// URLs and checks download -> size/SHA-256 -> extract -> package/version
/// verification (does not swap the real app folder/bundle).
int runUpdateSmoke(QApplication& app) {
#if defined(_WIN32)
    Q_UNUSED(app);
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    const QString root = tmp.path();
    const QString pkgName = QStringLiteral("Rona-v9.9.9-win64");
    const QString pkgDir = root + QStringLiteral("/pkg/") + pkgName;
    if (!QDir().mkpath(pkgDir + QStringLiteral("/resources/branding")) ||
        !QDir().mkpath(pkgDir + QStringLiteral("/core")) ||
        !QDir().mkpath(pkgDir + QStringLiteral("/data")) ||
        !QDir().mkpath(pkgDir + QStringLiteral("/platforms"))) {
        return 1;
    }
    const QString sourceExe =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("rona.exe"));
    if (!QFileInfo::exists(sourceExe)) {
        std::printf("rona: update smoke ok=0 error=missing-rona-exe\n");
        return 1;
    }
    if (!QFile::copy(sourceExe, pkgDir + QStringLiteral("/rona.exe"))) return 1;
    auto writeDummy = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        return file.write(bytes) == bytes.size();
    };
    if (!writeDummy(pkgDir + QStringLiteral("/ffmpeg.exe"), QByteArrayLiteral("fake-ffmpeg")) ||
        !writeDummy(pkgDir + QStringLiteral("/obs.dll"), QByteArrayLiteral("fake-obs")) ||
        !writeDummy(pkgDir + QStringLiteral("/Qt6Core.dll"), QByteArrayLiteral("fake-qt")) ||
        !writeDummy(pkgDir + QStringLiteral("/resources/branding/icon.ico"),
                    QByteArrayLiteral("fake-icon")) ||
        !writeDummy(pkgDir + QStringLiteral("/core/dummy.dll"), QByteArrayLiteral("fake-core")) ||
        !writeDummy(pkgDir + QStringLiteral("/data/dummy.txt"), QByteArrayLiteral("fake-data")) ||
        !writeDummy(pkgDir + QStringLiteral("/platforms/dummy.dll"),
                    QByteArrayLiteral("fake-platform"))) {
        return 1;
    }
    const QString zip = root + QStringLiteral("/Rona-v9.9.9-win64.zip");
    mz_zip_archive archive{};
    if (!mz_zip_writer_init_file(&archive, zip.toUtf8().constData(), 0)) return 1;
    auto addFile = [&](const QString& source, const QString& name) {
        return mz_zip_writer_add_file(
                   &archive, (pkgName + QLatin1Char('/') + name).toUtf8().constData(),
                   source.toUtf8().constData(), nullptr, 0, MZ_DEFAULT_COMPRESSION) == MZ_TRUE;
    };
    bool zipOk =
        addFile(pkgDir + QStringLiteral("/rona.exe"), QStringLiteral("rona.exe")) &&
        addFile(pkgDir + QStringLiteral("/ffmpeg.exe"), QStringLiteral("ffmpeg.exe")) &&
        addFile(pkgDir + QStringLiteral("/obs.dll"), QStringLiteral("obs.dll")) &&
        addFile(pkgDir + QStringLiteral("/Qt6Core.dll"), QStringLiteral("Qt6Core.dll")) &&
        addFile(pkgDir + QStringLiteral("/resources/branding/icon.ico"),
                QStringLiteral("resources/branding/icon.ico")) &&
        addFile(pkgDir + QStringLiteral("/core/dummy.dll"), QStringLiteral("core/dummy.dll")) &&
        addFile(pkgDir + QStringLiteral("/data/dummy.txt"), QStringLiteral("data/dummy.txt")) &&
        addFile(pkgDir + QStringLiteral("/platforms/dummy.dll"),
                QStringLiteral("platforms/dummy.dll"));
    if (zipOk) zipOk = mz_zip_writer_finalize_archive(&archive) == MZ_TRUE;
    mz_zip_writer_end(&archive);
    if (!zipOk) {
        std::printf("rona: update smoke ok=0 error=zip-failed\n");
        return 1;
    }
    bool hashOk = false;
    const QString sha = rona::UpdateInstaller::sha256OfFile(zip, &hashOk);
    if (!hashOk) return 1;
    {
        QFile shaFile(zip + QStringLiteral(".sha256"));
        if (!shaFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        shaFile.write((sha + QStringLiteral("  ") + QFileInfo(zip).fileName() +
                       QStringLiteral("\n"))
                          .toUtf8());
    }
    const QString currentApp = root + QStringLiteral("/current/Rona");
    if (!QDir().mkpath(currentApp)) return 1;
    if (!writeDummy(currentApp + QStringLiteral("/rona.exe"), QByteArrayLiteral("fake-current"))) {
        return 1;
    }
    qputenv("RONA_UPDATE_TEST_APP_DIR", currentApp.toUtf8());

    rona::UpdateInfo info;
    info.state = rona::UpdateInfo::State::UpdateAvailable;
    info.currentVersion = QStringLiteral("0.0.1");
    info.releaseTag = QStringLiteral("v9.9.9");
    info.releaseVersion = rona::UpdateChecker::currentVersion();
    info.assetName = QStringLiteral("Rona-v9.9.9-win64.zip");
    info.assetSize = QFileInfo(zip).size();
    info.assetUrl = QUrl::fromLocalFile(zip).toString();
    info.sha256Url = QUrl::fromLocalFile(zip + QStringLiteral(".sha256")).toString();

    auto runUpdateCase = [&](const rona::UpdateInfo& caseInfo, bool installerMode,
                             QString* outMessage) {
        rona::UpdateInstaller installer;
        QEventLoop loop;
        bool done = false;
        bool ok = false;
        QString message;
        QObject::connect(&installer, &rona::UpdateInstaller::finished, &loop,
                         [&](bool success, const QString& msg) {
                             done = true;
                             ok = success;
                             message = msg;
                             loop.quit();
                         });
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        installer.start(caseInfo);
        if (!done) loop.exec();
        bool valid = false;
        if (done && ok && installer.ready()) {
            if (installerMode) {
                // Setup.exe mode keeps the verified installer in staging and leaves
                // stagedAppPath empty until the detached helper runs it.
                valid = installer.stagedAppPath().isEmpty();
            } else {
                const QString stagedDir = installer.stagedAppPath();
                valid = QFileInfo::exists(stagedDir + QStringLiteral("/rona.exe")) &&
                        QFileInfo::exists(stagedDir + QStringLiteral("/ffmpeg.exe")) &&
                        QFileInfo::exists(stagedDir + QStringLiteral("/obs.dll")) &&
                        QFileInfo::exists(stagedDir + QStringLiteral("/Qt6Core.dll")) &&
                        QFileInfo(stagedDir + QStringLiteral("/resources")).isDir() &&
                        QFileInfo(stagedDir + QStringLiteral("/core")).isDir() &&
                        QFileInfo(stagedDir + QStringLiteral("/data")).isDir() &&
                        QFileInfo(stagedDir + QStringLiteral("/platforms")).isDir();
            }
        }
        if (outMessage) *outMessage = message;
        return valid;
    };
    QString zipMessage;
    const bool staged = runUpdateCase(info, false, &zipMessage);

    bool installerMode = false;
    QString setupMessage;
    const QString setup = root + QStringLiteral("/Rona-v9.9.9-win64-setup.exe");
    if (QFile::copy(sourceExe, setup)) {
        bool setupHashOk = false;
        const QString setupSha =
            rona::UpdateInstaller::sha256OfFile(setup, &setupHashOk);
        if (setupHashOk) {
            QFile setupShaFile(setup + QStringLiteral(".sha256"));
            if (setupShaFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                setupShaFile.write((setupSha + QStringLiteral("  ") +
                                    QFileInfo(setup).fileName() + QStringLiteral("\n"))
                                       .toUtf8());
                setupShaFile.close();
                rona::UpdateInfo setupInfo = info;
                setupInfo.assetName = QStringLiteral("Rona-v9.9.9-win64-setup.exe");
                setupInfo.assetSize = QFileInfo(setup).size();
                setupInfo.assetUrl = QUrl::fromLocalFile(setup).toString();
                setupInfo.sha256Url =
                    QUrl::fromLocalFile(setup + QStringLiteral(".sha256")).toString();
                installerMode = runUpdateCase(setupInfo, true, &setupMessage);
            }
        }
    }
    const bool passed = staged && installerMode;
    const QString message = staged ? setupMessage : zipMessage;
    std::printf("rona: update smoke ok=%d staged=%d installer=%d message=%s\n",
                passed ? 1 : 0, staged ? 1 : 0, installerMode ? 1 : 0,
                message.toUtf8().constData());
    std::fflush(stdout);
    qunsetenv("RONA_UPDATE_TEST_APP_DIR");
    return passed ? 0 : 1;
#elif defined(__APPLE__)
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    const QString root = tmp.path();
    const QString pkgDir = root + QStringLiteral("/pkg/Rona-v9.9.9-macos-arm64");
    const QString fakeApp = pkgDir + QStringLiteral("/Rona.app");
    QDir().mkpath(fakeApp + QStringLiteral("/Contents/MacOS"));
    auto writeExecutable = [](const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                   QFileDevice::ExeOwner);
    };
    if (!writeExecutable(fakeApp + QStringLiteral("/Contents/MacOS/rona")) ||
        !writeExecutable(fakeApp + QStringLiteral("/Contents/MacOS/ffmpeg")))
        return 1;
    {
        QFile plist(fakeApp + QStringLiteral("/Contents/Info.plist"));
        if (!plist.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        plist.write(R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>rona</string>
<key>CFBundleIdentifier</key><string>com.rona.smoke</string>
<key>CFBundleName</key><string>Rona</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>9.9.9</string>
<key>CFBundleVersion</key><string>9.9.9</string>
</dict></plist>
)");
    }
    if (QProcess::execute(QStringLiteral("/usr/bin/codesign"),
                          {QStringLiteral("--force"), QStringLiteral("--deep"),
                           QStringLiteral("--sign"), QStringLiteral("-"), fakeApp}) != 0) {
        std::printf("rona: update smoke ok=0 error=codesign-test-app-failed\n");
        return 1;
    }
    const QString zip = root + QStringLiteral("/Rona-v9.9.9-macos-arm64.zip");
    if (QProcess::execute(QStringLiteral("/usr/bin/ditto"),
                          {QStringLiteral("-c"), QStringLiteral("-k"),
                           QStringLiteral("--keepParent"), fakeApp, zip}) != 0) {
        std::printf("rona: update smoke ok=0 error=zip-failed\n");
        return 1;
    }
    bool hashOk = false;
    const QString sha = rona::UpdateInstaller::sha256OfFile(zip, &hashOk);
    if (!hashOk) return 1;
    {
        QFile shaFile(zip + QStringLiteral(".sha256"));
        if (!shaFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        shaFile.write((sha + QStringLiteral("  ") + QFileInfo(zip).fileName() +
                       QStringLiteral("\n"))
                          .toUtf8());
    }
    const QString currentApp = root + QStringLiteral("/current/Rona.app");
    QDir().mkpath(currentApp + QStringLiteral("/Contents/MacOS"));
    writeExecutable(currentApp + QStringLiteral("/Contents/MacOS/rona"));
    qputenv("RONA_UPDATE_TEST_APP_BUNDLE", currentApp.toUtf8());

    rona::UpdateInfo info;
    info.state = rona::UpdateInfo::State::UpdateAvailable;
    info.currentVersion = QStringLiteral("0.0.1");
    info.releaseTag = QStringLiteral("v9.9.9");
    info.releaseVersion = QStringLiteral("9.9.9");
    info.assetName = QStringLiteral("Rona-v9.9.9-macos-arm64.zip");
    info.assetSize = QFileInfo(zip).size();
    info.assetUrl = QUrl::fromLocalFile(zip).toString();
    info.sha256Url = QUrl::fromLocalFile(zip + QStringLiteral(".sha256")).toString();

    rona::UpdateInstaller installer;
    QEventLoop loop;
    bool done = false;
    bool ok = false;
    QString message;
    QObject::connect(&installer, &rona::UpdateInstaller::finished, &loop,
                     [&](bool success, const QString& msg) {
                         done = true;
                         ok = success;
                         message = msg;
                         loop.quit();
                     });
    QTimer::singleShot(60000, &loop, &QEventLoop::quit);
    installer.start(info);
    if (!done) loop.exec();
    const bool staged = ok && installer.ready() &&
                        QFileInfo::exists(installer.stagedAppPath() +
                                          QStringLiteral("/Contents/MacOS/rona")) &&
                        QFileInfo::exists(installer.stagedAppPath() +
                                          QStringLiteral("/Contents/MacOS/ffmpeg"));
    const bool passed = done && ok && staged;
    std::printf("rona: update smoke ok=%d staged=%d message=%s\n", passed ? 1 : 0,
                staged ? 1 : 0, message.toUtf8().constData());
    std::fflush(stdout);
    return passed ? 0 : 1;
#else
    Q_UNUSED(app);
    std::printf("rona: update smoke skipped (macOS/Windows only)\n");
    return 0;
#endif
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));
    QApplication::setApplicationVersion(rona::UpdateChecker::currentVersion());

    for (const QString& candidate : {
             rona::Paths::resourceDir() + QStringLiteral("/branding/icon.ico"),
             rona::Paths::resourceDir() + QStringLiteral("/branding/icon.png"),
             QStringLiteral("resources/branding/icon.ico"),
             QStringLiteral("resources/branding/icon.png")}) {
        if (QFile::exists(candidate)) {
            app.setWindowIcon(QIcon(candidate));
            break;
        }
    }

    rona::Paths::ensure();
    initCrashLog();
    CrashLogSession crashLogSession;
    if (qEnvironmentVariableIsSet("RONA_TEST_CRASH")) std::abort(); // crash-log test hook
    rona::Preferences::instance().load();
    rona::ui::applyTheme(app, QString::fromStdString(rona::Preferences::instance().theme));
    if (qEnvironmentVariableIsSet("RONA_THEME_SMOKE")) return runThemeSmoke();
    if (qEnvironmentVariableIsSet("RONA_UPDATE_SMOKE")) return runUpdateSmoke(app);
    if (qEnvironmentVariableIsSet("RONA_ADDON_SMOKE")) return runAddonSmoke(app);
    rona::platform::SpoutSender::instance().configure(
        rona::Preferences::instance().video.spoutEnabled,
        rona::Preferences::instance().video.spoutSenderName);
#if defined(RONA_HAVE_DISPLAY)
    rona::stage::RonaOutputPublisher::instance().configure(
        rona::Preferences::instance().video.stageOutputEnabled);
#endif

    const bool smokeRun = qEnvironmentVariableIsSet("RONA_SMOKE") ||
                          qEnvironmentVariableIsSet("RONA_SMOKE_CYCLES");
    const QString capturePath = qEnvironmentVariable("RONA_SPLASH_CAPTURE");
    const bool showSplash = !smokeRun && !qEnvironmentVariableIsSet("RONA_NO_SPLASH");

    std::unique_ptr<rona::ui::SplashScreen> splash;
    std::unique_ptr<rona::UpdateChecker> updateChecker;
    rona::UpdateInfo splashUpdateInfo;
    bool splashUpdateRequested = false;
    if (showSplash) {
        splash = std::make_unique<rona::ui::SplashScreen>();
        splash->setOnUpdateRequested([&splashUpdateRequested] { splashUpdateRequested = true; });
        splash->show();
        splash->raise();
        app.processEvents(QEventLoop::ExcludeUserInputEvents);

        updateChecker = std::make_unique<rona::UpdateChecker>();
        QObject::connect(
            updateChecker.get(), &rona::UpdateChecker::infoChanged, splash.get(),
            [screen = splash.get(), &splashUpdateInfo](const rona::UpdateInfo& info) {
                splashUpdateInfo = info;
                screen->setUpdateInfo(info);
                std::fprintf(stderr, "rona: update check state=%d latest=%s tag=%s message=%s\n",
                             static_cast<int>(info.state), info.latestVersion.toUtf8().constData(),
                             info.releaseTag.toUtf8().constData(),
                             info.message.toUtf8().constData());
            });
        updateChecker->check();

        // Deterministic splash capture for visual checks: renders the real splash with the
        // live update state, saves it as PNG, then exits without building the main window.
        if (!capturePath.isEmpty()) {
            int delay = 2600;
            if (qEnvironmentVariableIsSet("RONA_SPLASH_CAPTURE_DELAY_MS"))
                delay = std::max(200, qEnvironmentVariableIntValue("RONA_SPLASH_CAPTURE_DELAY_MS"));
            QTimer::singleShot(delay, &app, [screen = splash.get(), capturePath] {
                screen->grab().save(capturePath);
                QCoreApplication::quit();
            });
            const int rc = app.exec();
            updateChecker->abort();
            return rc;
        }
    }

    if (splash) {
        splash->setStartupStatus(QStringLiteral("Memulai mesin audio & video\u2026"));
        app.processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    rona::ObsHost host;
    const bool obs = host.start();
    if (obs) rona::render::registerSources();
    rona::platform::McpServer::instance().start();

    if (qEnvironmentVariableIsSet("RONA_COOK_SMOKE")) {
        const int cookRc = runCookSmoke(app);
        host.stop();
        rona::platform::McpServer::instance().stop();
        return cookRc;
    }
    if (qEnvironmentVariableIsSet("RONA_COOK_AUDIO_SMOKE")) {
        const int cookRc = runCookAudioSmoke(app);
        host.stop();
        rona::platform::McpServer::instance().stop();
        return cookRc;
    }

    // Headless check for CI and for verifying the libobs bootstrap without a window.
    if (qEnvironmentVariableIsSet("RONA_SMOKE")) {
        std::printf(
            "rona: obs=%d camera=%d audio_in=%d image=%d media=%d composition=%d\n",
            obs ? 1 : 0, rona::ObsHost::hasSource(rona::platform_sources::kCamera),
            rona::ObsHost::hasSource(rona::platform_sources::kAudioInput),
            rona::ObsHost::hasSource("image_source"),
            rona::ObsHost::hasSource("ffmpeg_source"),
            rona::ObsHost::hasSource("rona_composition"));
        host.stop();
        rona::platform::McpServer::instance().stop();
        return obs ? 0 : 1;
    }

    // Lifecycle stress: repeated startup/shutdown with a source created and destroyed,
    // to prove libobs can be hosted by a standalone app without leaking or crashing.
    if (qEnvironmentVariableIsSet("RONA_SMOKE_CYCLES")) {
        host.stop();
        const int cycles = std::max(1, qEnvironmentVariableIntValue("RONA_SMOKE_CYCLES"));
        for (int i = 0; i < cycles; ++i) {
            rona::ObsHost cycleHost;
            if (!cycleHost.start()) {
                std::fprintf(stderr, "rona: cycle %d start failed\n", i + 1);
                return 1;
            }
            rona::render::registerSources();
#if defined(RONA_HAVE_OBS)
            obs_source_t* source =
                obs_source_create_private("rona_composition", "Cycle", nullptr);
            if (!source) {
                std::fprintf(stderr, "rona: cycle %d source create failed\n", i + 1);
                return 1;
            }
            obs_source_release(source);
#endif
            cycleHost.stop();
            if ((i + 1) % 10 == 0) std::fprintf(stderr, "rona: cycles %d\n", i + 1);
        }
        std::printf("rona: cycles=%d ok\n", cycles);
        return 0;
    }

    int rc = 0;
    {
        if (splash) {
            splash->setStartupStatus(QStringLiteral("Menyiapkan antarmuka\u2026"));
            app.processEvents(QEventLoop::ExcludeUserInputEvents);
        }
        rona::ui::MainWindow window;
        rona::platform::McpServer::instance().setMainWindow(&window);
        rona::render::setMixState(window.mixState());
        std::fprintf(stderr, "rona-audio engine running=%d\n",
                     rona::render::AudioEngine::instance().running() ? 1 : 0);
        window.show();
        if (updateChecker) updateChecker->extendDeadline(4800);
        if (splash) {
            splash->finishWhenReady();
            splash->raise();
        }
        if (splashUpdateRequested &&
            splashUpdateInfo.state == rona::UpdateInfo::State::UpdateAvailable &&
            !splashUpdateInfo.assetUrl.isEmpty()) {
            const rona::UpdateInfo infoCopy = splashUpdateInfo;
            QTimer::singleShot(150, &window, [&window, infoCopy] {
                window.startAppUpdate(infoCopy);
            });
        }
        bool openedArgument = false;
        if (argc > 1) {
            const QString argument = QString::fromLocal8Bit(argv[1]);
            if (argument.endsWith(QStringLiteral(".rona"), Qt::CaseInsensitive)) {
                openedArgument = true;
                window.openProjectPath(argument);
            } else {
                window.addVideo(argument);
            }
        }
        // Fresh installs start on the bundled showcase project once. A project passed on
        // the command line, a recovered autosave or a second launch bypasses it.
        auto& preferences = rona::Preferences::instance();
        if (!openedArgument && !preferences.defaultProjectOpened &&
            !qEnvironmentVariableIsSet("RONA_NO_DEFAULT_PROJECT")) {
            const QString bundledProject = rona::Paths::defaultProjectPath();
            if (!bundledProject.isEmpty()) {
                // Work on a writable copy under Documents/Rona so File > Save never writes
                // into the signed app bundle. An existing user copy is opened as-is.
                const QString userCopy = rona::Paths::contentDir() +
                                         QStringLiteral("/Rona Demo V020.rona");
                QString openPath = userCopy;
                if (!QFile::exists(userCopy)) {
                    QDir().mkpath(rona::Paths::contentDir());
                    if (!QFile::copy(bundledProject, userCopy)) openPath = bundledProject;
                }
                if (window.openProjectPath(openPath)) {
                    preferences.defaultProjectOpened = true;
                    preferences.save();
                    std::fprintf(stderr, "rona: default project opened %s\n",
                                 openPath.toUtf8().constData());
                }
            }
        }
        rc = app.exec();
        rona::platform::McpServer::instance().setMainWindow(nullptr);
        rona::render::setMixState(nullptr);
    } // The window and its display are destroyed here, before libobs shuts down.

    host.stop();
    rona::platform::McpServer::instance().stop();
    return rc;
}
