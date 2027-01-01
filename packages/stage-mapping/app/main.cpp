#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMainWindow>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "stage_editor_widget.h"
#include "stage_gpu_host.h"
#include "stage_gpu_renderer.h"
#include "stage_mapping/compositor.h"
#include "stage_mapping/project.h"

namespace {

void imageToQImage(const rona::stage::Image& img, QImage& out) {
    out = QImage(img.width, img.height, QImage::Format_RGBA8888);
    for (int y = 0; y < img.height; ++y)
        std::copy_n(img.rgba.data() + static_cast<size_t>(y) * img.width * 4, img.width * 4,
                    out.scanLine(y));
}

rona::stage::Image makeChecker(int w, int h) {
    rona::stage::Image img;
    img.allocate(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* px = &img.rgba[(static_cast<size_t>(y) * w + x) * 4];
            const int cell = ((x / 48) + (y / 48)) % 2;
            px[0] = cell ? 235 : 40;
            px[1] = static_cast<uint8_t>((x * 255) / std::max(1, w - 1));
            px[2] = cell ? 70 : 200;
            px[3] = 255;
        }
    }
    return img;
}

struct DiffStats {
    double mean = 0.0;
    int maxDiff = 0;
    double over8 = 0.0;
};

DiffStats compareImages(const rona::stage::Image& a, const rona::stage::Image& b) {
    DiffStats s;
    if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height) {
        s.mean = 999.0;
        s.maxDiff = 255;
        s.over8 = 1.0;
        return s;
    }
    const size_t n = static_cast<size_t>(a.width) * a.height;
    double sum = 0.0;
    size_t over = 0;
    for (size_t i = 0; i < n; ++i) {
        int maxCh = 0;
        for (int c = 0; c < 3; ++c) {
            const int d = std::abs(static_cast<int>(a.rgba[i * 4 + c]) -
                                   static_cast<int>(b.rgba[i * 4 + c]));
            sum += d;
            maxCh = std::max(maxCh, d);
        }
        s.maxDiff = std::max(s.maxDiff, maxCh);
        if (maxCh > 8) ++over;
    }
    s.mean = sum / static_cast<double>(n * 3);
    s.over8 = static_cast<double>(over) / static_cast<double>(n);
    return s;
}

int runGpuSelfTest(const QString& outDir) {
    QDir().mkpath(outDir);
    QFile reportFile(outDir + QStringLiteral("/report.txt"));
    reportFile.open(QIODevice::WriteOnly | QIODevice::Text);
    QTextStream report(&reportFile);

    rona::stage::StageProject project = rona::stage::makeDefaultProject();
    project.useRonaDefault = true;
    project.useTestCard = false;
    rona::stage::StageDef* stage = rona::stage::activeStage(project);
    if (!stage) {
        report << "no active stage\n";
        return 2;
    }
    stage->canvasWidth = 640;
    stage->canvasHeight = 360;
    stage->background = rona::stage::Rgba{20, 24, 32, 255};

    rona::stage::SourceDef src;
    src.id = project.nextId++;
    src.name = "Checker";
    src.kind = rona::stage::SourceKind::Media;
    src.locator = "checker";
    project.sources.push_back(src);

    rona::stage::LayerDef layer;
    layer.id = project.nextId++;
    layer.name = "Checker layer";
    layer.sourceId = src.id;
    layer.zOrder = 0;
    layer.dest = rona::stage::RectF{0.14f, 0.1f, 0.7f, 0.8f};
    layer.rotationDeg = 12.0f;
    layer.opacity = 0.9f;
    layer.crop = rona::stage::CropDef{0.05f, 0.02f, 0.04f, 0.0f};
    layer.blend = rona::stage::BlendMode::Normal;
    stage->layers.push_back(layer);

    rona::stage::LayerDef addLayer = layer;
    addLayer.id = project.nextId++;
    addLayer.name = "Add layer";
    addLayer.zOrder = 1;
    addLayer.dest = rona::stage::RectF{0.55f, 0.5f, 0.4f, 0.4f};
    addLayer.rotationDeg = -24.0f;
    addLayer.opacity = 0.5f;
    addLayer.crop = rona::stage::CropDef{};
    addLayer.blend = rona::stage::BlendMode::Add;
    stage->layers.push_back(addLayer);

    rona::stage::ScreenDef& screen = project.displays.front();
    screen.width = 640;
    screen.height = 360;
    screen.adjustments.opacity = 0.95f;
    screen.adjustments.brightness = 1.04f;
    screen.adjustments.contrast = 1.03f;
    screen.adjustments.r = 1.0f;
    screen.adjustments.g = 0.98f;
    screen.adjustments.b = 0.96f;

    rona::stage::SliceDef& slice = project.slices.front();
    slice.id = project.nextId++;
    slice.name = "Main slice";
    slice.screenId = screen.id;
    slice.zOrder = 0;
    slice.input.mode = rona::stage::RegionMode::Rect;
    slice.input.region = rona::stage::RectF{0.08f, 0.06f, 0.62f, 0.7f};
    slice.input.rotationDeg = 7.0f;
    slice.input.mask = rona::stage::makeMaskPreset("circle");
    slice.input.mask.enabled = true;
    slice.output.x = 0.02f;
    slice.output.y = -0.01f;
    slice.output.scaleX = 0.94f;
    slice.output.scaleY = 0.9f;
    slice.output.rotationDeg = 5.0f;
    slice.output.perspective = {rona::stage::Point2f{0.02f, 0.02f},
                                rona::stage::Point2f{0.98f, 0.01f},
                                rona::stage::Point2f{0.97f, 0.99f},
                                rona::stage::Point2f{0.03f, 0.98f}};
    slice.output.mesh.cols = 4;
    slice.output.mesh.rows = 4;
    slice.output.mesh.offsets.assign(16, rona::stage::Point2f{0.0f, 0.0f});
    slice.output.mesh.offsets[5] = {0.02f, -0.015f};
    slice.output.mesh.offsets[10] = {-0.018f, 0.02f};
    slice.output.color.brightness = 1.05f;
    slice.output.color.contrast = 1.02f;
    slice.output.blend.left = 0.08f;
    slice.output.blend.right = 0.04f;
    slice.output.blend.gamma = 2.2f;
    slice.output.blend.power = 2.0f;
    slice.output.blend.luminance = 0.5f;

    rona::stage::SliceDef second;
    second.id = project.nextId++;
    second.name = "Poly slice";
    second.screenId = screen.id;
    second.zOrder = 1;
    second.input.mode = rona::stage::RegionMode::Polygon;
    second.input.polygon = {rona::stage::Point2f{0.5f, 0.1f}, rona::stage::Point2f{0.95f, 0.15f},
                            rona::stage::Point2f{0.92f, 0.9f}, rona::stage::Point2f{0.55f, 0.85f}};
    second.output.x = 0.44f;
    second.output.y = 0.45f;
    second.output.scaleX = 0.5f;
    second.output.scaleY = 0.45f;
    second.output.flipH = true;
    second.output.blackBg = false;
    second.output.blend.top = 0.05f;
    project.slices.push_back(second);

    rona::stage::normalizeProject(project);

    const rona::stage::Image baseImg = rona::stage::makeTestCard(640, 360);
    const rona::stage::Image sourceImg = makeChecker(320, 180);

    // CPU reference
    rona::stage::SourceRuntime runtime;
    runtime.configure(project);
    runtime.ingestFrame(src.id, sourceImg, 1);
    rona::stage::StageCompositor compositor;
    const auto t0 = std::chrono::steady_clock::now();
    rona::stage::Image cpuStage = compositor.renderStage(project, runtime, &baseImg);
    const auto t1 = std::chrono::steady_clock::now();
    rona::stage::Image cpuScreen = compositor.renderScreen(project, cpuStage, screen, false);
    const auto t2 = std::chrono::steady_clock::now();

    // GPU
    rona::stage::StageGpuRenderer gpu;
    std::string error;
    if (!gpu.start(&error)) {
        report << "gpu start failed: " << QString::fromStdString(error) << "\n";
        return 3;
    }
    std::map<uint64_t, std::shared_ptr<const rona::stage::Image>> frames;
    frames[src.id] = std::make_shared<rona::stage::Image>(sourceImg);
    auto base = std::make_shared<rona::stage::Image>(baseImg);
    std::map<uint64_t, rona::stage::TestPatternMode> modes;
    modes[screen.id] = rona::stage::TestPatternMode::None;
    gpu.setScene(project, frames, base, modes);

    rona::stage::Image gpuScreen;
    const auto g0 = std::chrono::steady_clock::now();
    const bool readOk = gpu.readScreenImage(screen.id, gpuScreen);
    const auto g1 = std::chrono::steady_clock::now();
    // second call measures steady-state (cached path then re-rendered)
    gpu.setScene(project, frames, base, modes);
    rona::stage::Image gpuScreen2;
    gpu.readScreenImage(screen.id, gpuScreen2);
    const auto g2 = std::chrono::steady_clock::now();

    const DiffStats diff = compareImages(cpuScreen, gpuScreen);
    const double cpuMs =
        std::chrono::duration<double, std::milli>(t2 - t0).count();
    const double gpuMs = std::chrono::duration<double, std::milli>(g1 - g0).count();
    const double gpuMs2 = std::chrono::duration<double, std::milli>(g2 - g1).count();

    report << "cpu_render_ms=" << cpuMs << "\n";
    report << "gpu_readback_first_ms=" << gpuMs << "\n";
    report << "gpu_readback_second_ms=" << gpuMs2 << "\n";
    report << "gpu_read_ok=" << (readOk ? 1 : 0) << "\n";
    report << "gpu_stage_size=" << cpuStage.width << "x" << cpuStage.height << "\n";
    report << "gpu_screen_size=" << gpuScreen.width << "x" << gpuScreen.height << "\n";
    report << "mean_abs_diff=" << diff.mean << "\n";
    report << "max_diff=" << diff.maxDiff << "\n";
    report << "fraction_over8=" << diff.over8 << "\n";

    QImage q;
    if (cpuStage.valid()) {
        imageToQImage(cpuStage, q);
        q.save(outDir + QStringLiteral("/cpu_stage.png"));
    }
    if (gpuScreen.valid()) {
        imageToQImage(gpuScreen, q);
        q.save(outDir + QStringLiteral("/gpu_screen.png"));
    }
    if (cpuScreen.valid()) {
        imageToQImage(cpuScreen, q);
        q.save(outDir + QStringLiteral("/cpu_screen.png"));
    }

    // Diagnostic test modes on GPU
    for (auto [modeName, mode] : {std::pair<const char*, rona::stage::TestPatternMode>{
                                      "white", rona::stage::TestPatternMode::White},
                                  {"muted", rona::stage::TestPatternMode::Muted},
                                  {"masked", rona::stage::TestPatternMode::Masked},
                                  {"pattern", rona::stage::TestPatternMode::Pattern}}) {
        auto modeMap = modes;
        modeMap[screen.id] = mode;
        gpu.setScene(project, frames, base, modeMap);
        rona::stage::Image gpuMode;
        const bool ok = gpu.readScreenImage(screen.id, gpuMode);
        rona::stage::Image cpuMode =
            compositor.renderScreen(project, cpuStage, screen, false, nullptr, mode);
        const DiffStats modeDiff = compareImages(cpuMode, gpuMode);
        report << "mode_" << modeName << "_ok=" << (ok ? 1 : 0)
               << " mean=" << modeDiff.mean << " max=" << modeDiff.maxDiff
               << " over8=" << modeDiff.over8 << "\n";
        if (gpuMode.valid()) {
            imageToQImage(gpuMode, q);
            q.save(outDir + QStringLiteral("/gpu_mode_%1.png").arg(modeName));
        }
    }

    // Sample .rsm for visual UI checks: test-card base + internal animated TestPattern
    // layers so the standalone app renders content without external sources.
    rona::stage::StageProject sample = project;
    sample.useTestCard = true;
    sample.useRonaDefault = false;
    for (auto& sourceDef : sample.sources) {
        sourceDef.kind = rona::stage::SourceKind::TestPattern;
        sourceDef.locator.clear();
    }
    if (const auto saved = rona::stage::saveRsm(outDir.toStdString() + "/sample.rsm", sample);
        !saved.ok) {
        report << "save sample failed: " << QString::fromStdString(saved.error) << "\n";
    }

    report.flush();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona Display"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona Display"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));

    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QStringLiteral("--gpu-selftest")) {
            const QString outDir = i + 1 < args.size() ? args.at(i + 1) : QStringLiteral(".");
            const int result = runGpuSelfTest(outDir);
            rona::stage::StageGpuHost::shutdownIfOwned();
            return result;
        }
    }

    int result = 0;
    {
        QMainWindow window;
        window.setWindowTitle(QStringLiteral("Rona Display - Standalone"));
        auto* editor = new rona::stage::StageEditorWidget(&window);
        window.setCentralWidget(editor);
        window.resize(1280, 800);

        for (int i = 1; i < args.size(); ++i) {
            const QString arg = args.at(i);
            if (arg == QStringLiteral("--project") || arg == QStringLiteral("--rsm")) {
                if (i + 1 < args.size()) editor->loadProjectFile(args.at(++i));
            } else if (!arg.startsWith(QStringLiteral("--"))) {
                editor->loadProjectFile(arg);
            }
        }

        window.show();
        result = app.exec();
    }
    // Standalone owns the libobs runtime started by the GPU pipeline; the window (and its
    // obs_displays/renderer) is destroyed first. Embedded RONA keeps its ObsHost alive.
    rona::stage::StageGpuHost::shutdownIfOwned();
    return result;
}
