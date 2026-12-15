#include "render/node_graph_source.h"

#if defined(RONA_HAVE_OBS)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <obs.h>
#include <graphics/graphics.h>
#include <util/platform.h>

#include <QBrush>
#include <QColor>
#include <QImage>
#include <QImageReader>
#include <QFileInfo>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include "core/drum_player.h"
#include "core/drum_sequencer.h"
#include "core/infinite_modules.h"
#include "core/instrument_dsp.h"
#include "core/midi_fx.h"
#include "core/midi_sequencer.h"
#include "core/node_graph.h"
#include "core/syntetika_modules.h"
#include "platform/midi_output.h"
#include "render/particle_morph.h"
#include "render/hypercube.h"
#include "render/typography.h"

namespace rona::render {
namespace {

using core::CompiledGraph;
using core::NodeGraph;
using core::NodeTypeSpec;

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 720;
constexpr int kMaxDimension = 4096;
constexpr float kAudioBlockSeconds = 1.0f / 48000.0f;

// --- parameters -----------------------------------------------------------

float paramFloat(const core::json& params, const char* key, float fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}

QString paramString(const core::json& params, const char* key, const char* fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                                 : QString::fromUtf8(fallback);
}

bool paramBool(const core::json& params, const char* key, bool fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

QColor paramColor(const core::json& params, const char* key, const char* fallback) {
    QColor color(paramString(params, key, fallback));
    return color.isValid() ? color : QColor(fallback);
}

float clamp(float v, float low, float high) { return std::max(low, std::min(high, v)); }

// --- visual graph ---------------------------------------------------------

QImage makeNoiseTile(uint32_t seed) {
    QImage tile(256, 256, QImage::Format_ARGB32_Premultiplied);
    uint32_t state = seed ? seed : 0x9e3779b9u;
    for (int y = 0; y < tile.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(tile.scanLine(y));
        for (int x = 0; x < tile.width(); ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const int v = static_cast<int>(state & 0xFF);
            row[x] = qRgba(v, v, v, 255);
        }
    }
    return tile;
}

/// Pictures for the Image node are loaded once and kept; a graph re-renders every frame
/// and re-reading the file would stall the video thread. The key includes size and mtime,
/// so replacing the file on disk picks it up without a restart.
QImage cachedPicture(const QString& path) {
    static std::unordered_map<std::string, QImage> cache;
    if (path.isEmpty()) return QImage();
    const QFileInfo info(path);
    const std::string key = path.toStdString() + "|" +
                            std::to_string(info.size()) + "|" +
                            std::to_string(info.lastModified().toMSecsSinceEpoch());
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    QImage image;
    if (!image.load(path)) image = QImage();
    if (cache.size() > 8) cache.clear();
    cache.emplace(key, image);
    return image;
}

/// A test card never changes until its size or options do, so it is painted once and
/// reused. Re-drawing it every frame would cost more than the animation it is measuring.
QImage testCardImage(int width, int height, const QColor& line, const QColor& background,
                     bool bars, bool grid, bool circles) {
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(background);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (bars) {
        static const char* kBarColors[] = {"#FFFFFF", "#FFFF00", "#00FFFF", "#00FF00",
                                           "#FF00FF", "#FF0000", "#0000FF"};
        const int barHeight = static_cast<int>(height * 0.62);
        const double barWidth = static_cast<double>(width) / 7.0;
        for (int i = 0; i < 7; ++i) {
            QColor color(kBarColors[i]);
            color.setAlphaF(0.88f);
            painter.fillRect(QRectF(i * barWidth, 0, barWidth + 1.0, barHeight), color);
        }
        // Grey steps under the bars, so contrast and banding are visible.
        for (int i = 0; i < 10; ++i) {
            const int level = static_cast<int>(255.0 * i / 9.0);
            painter.fillRect(QRectF(i * width / 10.0, barHeight, width / 10.0 + 1.0,
                                    height * 0.12),
                             QColor(level, level, level));
        }
    }

    QColor gridColor = line;
    gridColor.setAlphaF(0.35f);
    if (grid) {
        painter.setPen(QPen(gridColor, 1.0));
        for (int i = 1; i < 16; ++i) {
            const double x = width * i / 16.0;
            painter.drawLine(QPointF(x, 0), QPointF(x, height));
        }
        for (int i = 1; i < 9; ++i) {
            const double y = height * i / 9.0;
            painter.drawLine(QPointF(0, y), QPointF(width, y));
        }
    }

    if (circles) {
        QColor circleColor = line;
        circleColor.setAlphaF(0.75f);
        painter.setPen(QPen(circleColor, 1.5));
        painter.setBrush(Qt::NoBrush);
        const double minDim = std::min(width, height);
        for (int i = 1; i <= 5; ++i) {
            const double radius = minDim * 0.09 * i;
            painter.drawEllipse(QPointF(width * 0.5, height * 0.5), radius, radius);
        }
        painter.drawLine(QPointF(width * 0.5, 0), QPointF(width * 0.5, height));
        painter.drawLine(QPointF(0, height * 0.5), QPointF(width, height * 0.5));
    }

    QColor border = line;
    border.setAlphaF(0.85f);
    painter.setPen(QPen(border, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(1, 1, width - 2, height - 2));

    QFont label(QStringLiteral("Segoe UI"));
    label.setPixelSize(std::max(10, height / 34));
    label.setBold(true);
    painter.setFont(label);
    painter.setPen(QColor("#FFFFFF"));
    painter.drawText(QRectF(16, height - height / 12.0 - 6, width - 32, height / 12.0),
                     Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("RONA \u00b7 TEST CARD"));
    painter.drawText(QRectF(16, height - height / 12.0 - 6, width - 32, height / 12.0),
                     Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("%1\u00d7%2").arg(width).arg(height));
    painter.end();
    return image;
}

/// Cached variant: same size and options -> same image.
QImage cachedTestCard(int width, int height, const QColor& line, const QColor& background,
                      bool bars, bool grid, bool circles) {
    static std::unordered_map<std::string, QImage> cache;
    const std::string key = std::to_string(width) + "x" + std::to_string(height) + "/" +
                            std::to_string(line.rgba()) + "/" +
                            std::to_string(background.rgba()) + (bars ? "b" : "-") +
                            (grid ? "g" : "-") + (circles ? "c" : "-");
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 8) cache.clear();
    QImage image = testCardImage(width, height, line, background, bars, grid, circles);
    cache[key] = image;
    return image;
}

struct ClipVectorTransform {
    float posXNorm = 0.0f;
    float posYNorm = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotationDeg = 0.0f;
};

QImage renderVisual(const CompiledGraph& compiled, double time, double beat, int width,
                    int height, const QImage& noiseTile,
                    const ClipVectorTransform& clipXform = {}) {
    if (width <= 0 || height <= 0) return QImage();

    QImage empty;
    auto lazyEmpty = [&]() -> const QImage& {
        if (empty.isNull()) {
            empty = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
            empty.fill(Qt::transparent);
        }
        return empty;
    };

    std::unordered_map<uint32_t, QImage> images;
    std::unordered_map<uint32_t, float> floatOutputs;
    const NodeGraph& graph = compiled.graph;
    QImage result;
    QImage lastVisual;
    bool foundOutput = false;

    for (size_t index : compiled.order) {
        if (index >= graph.nodes.size()) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        if (node.type == "frame") continue;
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec) continue;
        const core::json& params = node.params;

        if (spec->domain == core::NodeDomain::Audio) {
            // Evaluate Float-producing audio/control nodes at the current frame time/beat so
            // in-graph Float cables can modulate visual node parameters (P1-9).
            if (node.type == "lfo") {
                const double rateHz =
                    std::max(0.0, static_cast<double>(paramFloat(params, "rate", 0.5f)));
                const double phase = std::fmod(time * rateHz, 1.0);
                const float depth = paramFloat(params, "depth", 1.0f);
                const QString wave = paramString(params, "wave", "sine");
                double w = std::sin(phase * 6.283185307179586);
                if (wave == QStringLiteral("saw")) w = phase * 2.0 - 1.0;
                else if (wave == QStringLiteral("square")) w = phase < 0.5 ? 1.0 : -1.0;
                floatOutputs[node.id] = static_cast<float>(w) * depth;
            } else if (node.type == "envelope") {
                const double interval =
                    std::max(0.125, static_cast<double>(paramFloat(params, "beats", 1.0f)));
                const double localBeats =
                    beat - std::floor(beat / interval) * interval;
                const double bpmRate = (time > 1e-6 && beat > 1e-6) ? (beat / time) : 2.0;
                const double elapsed = localBeats / std::max(0.1, bpmRate);
                const double attack =
                    std::max(0.001, static_cast<double>(paramFloat(params, "attack", 0.01f)));
                const double decay =
                    std::max(0.001, static_cast<double>(paramFloat(params, "decay", 0.18f)));
                const double sustain =
                    std::clamp(static_cast<double>(paramFloat(params, "sustain", 0.65f)), 0.0, 1.0);
                double env = sustain;
                if (elapsed < attack)
                    env = elapsed / attack;
                else if (elapsed < attack + decay)
                    env = 1.0 + (sustain - 1.0) * ((elapsed - attack) / decay);
                floatOutputs[node.id] = static_cast<float>(env);
            } else if (node.type == "sequencer") {
                core::SequencerConfig seqCfg = core::sequencerConfigFromJson(params);
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    if (const auto cit = nodeIt->second.find("pad_x"); cit != nodeIt->second.end()) {
                        if (const auto fit = floatOutputs.find(graph.nodes[cit->second].id);
                            fit != floatOutputs.end())
                            seqCfg.pad_x = std::clamp(seqCfg.pad_x + fit->second * 0.5f, 0.0f, 1.0f);
                    }
                    if (const auto cit = nodeIt->second.find("pad_y"); cit != nodeIt->second.end()) {
                        if (const auto fit = floatOutputs.find(graph.nodes[cit->second].id);
                            fit != floatOutputs.end())
                            seqCfg.pad_y = std::clamp(seqCfg.pad_y + fit->second * 0.5f, 0.0f, 1.0f);
                    }
                }
                core::MidiSequencerEngine engine;
                engine.configure(seqCfg);
                floatOutputs[node.id] = engine.evaluateModulationAtBeat(beat);
            } else if (node.type == "drum_sequencer") {
                core::DrumSequencerConfig dseqCfg =
                    core::drumSequencerConfigFromJson(params, node.data);
                core::DrumSequencerEngine dseq;
                dseq.configure(dseqCfg);
                const double posBeat = std::max(0.0, beat);
                const int stepsPerBar = core::stepsPerStandardMeasure(dseqCfg.step_interval);
                const int totalSteps = dseq.numSteps();
                const double stepPos = posBeat * (static_cast<double>(stepsPerBar) / 4.0);
                const int col = static_cast<int>(std::floor(stepPos)) % std::max(1, totalSteps);
                const int measureIdx = static_cast<int>(std::floor(posBeat / 4.0));
                float peakVel = 0.0f;
                for (int r = 0; r < dseq.numRows(); ++r) {
                    if (dseq.isMetaStepActive(measureIdx, col, r)) {
                        peakVel = std::max(peakVel, dseq.getCell(col, r));
                    }
                }
                const float stepPhase =
                    static_cast<float>(stepPos - std::floor(stepPos));
                floatOutputs[node.id] =
                    std::clamp(peakVel * std::exp(-stepPhase * 2.5f), 0.0f, 1.0f);
            } else if (node.type == "euclidean_sequencer") {
                core::EuclideanSequencerConfig eCfg =
                    core::euclideanSequencerConfigFromJson(params);
                core::EuclideanSequencerEngine eEng;
                eEng.configure(eCfg);
                const double posBeat = std::max(0.0, beat);
                const double barPos = std::fmod(posBeat / 4.0, 1.0);
                float peak = 0.0f;
                for (int r = 0; r < core::kNumEuclideanRings; ++r) {
                    const int len = std::max(1, eCfg.rings[static_cast<size_t>(r)].steps);
                    const double stepPos = barPos * len;
                    const int sIdx = static_cast<int>(std::floor(stepPos)) % len;
                    const float stepPhase = static_cast<float>(stepPos - std::floor(stepPos));
                    peak = std::max(peak, eEng.ringStepValue(r, sIdx) * std::exp(-stepPhase * 3.2f));
                }
                floatOutputs[node.id] = std::clamp(peak, 0.0f, 1.0f);
            } else if (node.type == "m185_sequencer") {
                core::M185SequencerConfig mCfg =
                    core::m185SequencerConfigFromJson(params, node.data);
                core::M185SequencerEngine mEng;
                mEng.configure(mCfg);
                const int stIdx = mEng.activeStageIndex(beat);
                const core::M185Step& st = mCfg.steps[static_cast<size_t>(stIdx)];
                const float normPitch =
                    std::clamp(static_cast<float>(st.pitch - 36) / 48.0f, 0.1f, 1.0f);
                floatOutputs[node.id] =
                    (st.gate == core::M185GateType::Rest) ? 0.0f : normPitch;
            } else if (node.type == "pumper") {
                core::PumperConfig pCfg = core::pumperConfigFromJson(params);
                core::PumperEngine pEng;
                pEng.configure(pCfg);
                floatOutputs[node.id] = pEng.evaluateAtBeat(beat);
            } else if (node.type == "bouncing_balls") {
                core::BouncingBallsConfig bCfg = core::bouncingBallsConfigFromJson(params);
                core::BouncingBallsEngine bEng;
                bEng.configure(bCfg);
                float maxH = 0.0f;
                for (int b = 0; b < bCfg.num_balls; ++b)
                    maxH = std::max(maxH, bEng.ballHeightAtBeat(b, beat));
                floatOutputs[node.id] = maxH;
            } else if (node.type == "synth" || node.type == "drum_synth" ||
                       node.type == "drum_player" || node.type == "karplus_strong" ||
                       node.type == "model_d" || node.type == "granulator" ||
                       node.type == "stutter" || node.type == "metallic" ||
                       node.type == "wavetable" || node.type == "transient_shaper" ||
                       node.type == "audio_analyze" || node.type == "arpeggiator") {
                // Evaluate instrument envelope follower at the current beat for visual modulation.
                // Every beat (quarter note) and every triggered 16th/ratchet step produces a
                // punchy exponential visual envelope pulse.
                const double posBeat = std::max(0.0, beat);
                const double beatFrac = posBeat - std::floor(posBeat);
                float envVal = static_cast<float>(std::exp(-beatFrac * 5.5)) * 0.65f;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("in");
                    if (cit != nodeIt->second.end() && cit->second < graph.nodes.size()) {
                        const core::NodeGraphNode& srcNode = graph.nodes[cit->second];
                        if (srcNode.type == "sequencer") {
                            core::SequencerConfig seqCfg = core::sequencerConfigFromJson(srcNode.params);
                            core::MidiSequencerEngine engine;
                            engine.configure(seqCfg);
                            const uint32_t stepIdx = static_cast<uint32_t>(std::floor(posBeat * 4.0));
                            const float stepFrac = static_cast<float>(posBeat * 4.0 - std::floor(posBeat * 4.0));
                            const core::StepSignal sig = engine.stepAt(stepIdx);
                            if (sig.trigger) {
                                const uint8_t ratchets = std::max<uint8_t>(1u, sig.ratchet_count);
                                const float subFrac = std::fmod(stepFrac * ratchets, 1.0f);
                                const float stepPulse = sig.velocity * std::exp(-subFrac * 4.2f);
                                envVal = std::max(envVal, stepPulse);
                            }
                        } else if (srcNode.type == "drum_sequencer") {
                            core::DrumSequencerConfig dseqCfg =
                                core::drumSequencerConfigFromJson(srcNode.params, srcNode.data);
                            core::DrumSequencerEngine dseq;
                            dseq.configure(dseqCfg);
                            const int stepsPerBar =
                                core::stepsPerStandardMeasure(dseqCfg.step_interval);
                            const int totalSteps = dseq.numSteps();
                            const double stepPos =
                                posBeat * (static_cast<double>(stepsPerBar) / 4.0);
                            const int col =
                                static_cast<int>(std::floor(stepPos)) % std::max(1, totalSteps);
                            const float stepFrac =
                                static_cast<float>(stepPos - std::floor(stepPos));
                            const int measureIdx = static_cast<int>(std::floor(posBeat / 4.0));
                            float hitStrength = 0.0f;
                            for (int r = 0; r < dseq.numRows(); ++r) {
                                if (!dseq.isMetaStepActive(measureIdx, col, r)) continue;
                                const float cell = dseq.getCell(col, r);
                                // Kick (0, 4, 8, 12), Clap (1, 9), Snare (5, 13) give strong visual punch
                                const float rowWeight =
                                    (r % 4 == 0) ? 1.0f
                                    : (r % 4 == 1) ? 0.90f
                                                   : 0.55f;
                                hitStrength = std::max(hitStrength, cell * rowWeight);
                            }
                            if (hitStrength > 0.01f) {
                                const float stepPulse =
                                    hitStrength * std::exp(-stepFrac * 4.0f);
                                envVal = std::max(envVal, stepPulse);
                            }
                        }
                    }
                }
                floatOutputs[node.id] = std::clamp(envVal, 0.0f, 1.0f);
            }
            continue;
        }
        if (spec->domain != core::NodeDomain::Visual) continue;

        auto inputImage = [&](const char* port) -> QImage {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return lazyEmpty();
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end()) return lazyEmpty();
            const auto imageIt = images.find(graph.nodes[cableIt->second].id);
            return imageIt == images.end() ? lazyEmpty() : imageIt->second;
        };

        auto evalParam = [&](const char* key, float fallback) -> float {
            float base = paramFloat(params, key, fallback);
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return base;
            const auto cableIt = nodeIt->second.find(key);
            if (cableIt == nodeIt->second.end()) return base;
            const uint32_t srcId = graph.nodes[cableIt->second].id;
            const auto fIt = floatOutputs.find(srcId);
            if (fIt == floatOutputs.end()) return base;
            float low = 0.0f;
            float high = 1.0f;
            for (const core::NodeParamSpec& pSpec : spec->params) {
                if (pSpec.key == key) {
                    low = pSpec.minimum;
                    high = pSpec.maximum;
                    break;
                }
            }
            const float span = high - low;
            return clamp(base + fIt->second * span * 0.28f, low, high);
        };

        auto evalParamOn = [&](size_t targetIdx, const core::json& targetParams,
                               const NodeTypeSpec* targetSpec, const char* key,
                               float fallback) -> float {
            float base = paramFloat(targetParams, key, fallback);
            if (!targetSpec) return base;
            const auto nodeIt = compiled.inputs.find(targetIdx);
            if (nodeIt == compiled.inputs.end()) return base;
            const auto cableIt = nodeIt->second.find(key);
            if (cableIt == nodeIt->second.end()) return base;
            const uint32_t srcId = graph.nodes[cableIt->second].id;
            const auto fIt = floatOutputs.find(srcId);
            if (fIt == floatOutputs.end()) return base;
            float low = 0.0f;
            float high = 1.0f;
            for (const core::NodeParamSpec& pSpec : targetSpec->params) {
                if (pSpec.key == key) {
                    low = pSpec.minimum;
                    high = pSpec.maximum;
                    break;
                }
            }
            const float span = high - low;
            return clamp(base + fIt->second * span * 0.28f, low, high);
        };

        // Helper to paint a vector Shape or Pattern directly onto `painter` with an arbitrary
        // vector transform (combining the clip-level FFT/Transform and any in-graph Transform
        // node), so scaling or rotating a shape/pattern NEVER crops at an intermediate bitmap
        // boundary or shrinks a background canvas box.
        auto paintVectorShape = [&](QPainter& painter, size_t sIdx,
                                    const core::json& sParams, const NodeTypeSpec* sSpec,
                                    double extraPosX, double extraPosY, double extraScaleX,
                                    double extraScaleY, double extraRot) {
            const float size = clamp(evalParamOn(sIdx, sParams, sSpec, "size", 0.5f), 0.01f, 2.5f);
            const double baseExtent = std::min(width, height) * static_cast<double>(size);
            const double cx = width * 0.5 + clipXform.posXNorm * width + extraPosX;
            const double cy = height * 0.5 + clipXform.posYNorm * height + extraPosY;
            const double sx = static_cast<double>(clipXform.scaleX) * extraScaleX;
            const double sy = static_cast<double>(clipXform.scaleY) * extraScaleY;
            const double rot = static_cast<double>(clipXform.rotationDeg) + extraRot;

            painter.save();
            painter.translate(cx, cy);
            if (std::fabs(rot) > 1e-4) painter.rotate(rot);
            painter.scale(sx, sy);
            const QRectF rect(-baseExtent * 0.5, -baseExtent * 0.5, baseExtent, baseExtent);
            painter.setPen(Qt::NoPen);
            painter.setBrush(paramColor(sParams, "color", "#80FFD2"));
            if (paramString(sParams, "shape", "circle") == QStringLiteral("rect"))
                painter.drawRect(rect);
            else
                painter.drawEllipse(rect);
            painter.restore();
        };

        auto paintVectorPattern = [&](QPainter& painter, const QRect& fullRect, size_t pIdx,
                                      const core::json& pParams, const NodeTypeSpec* pSpec,
                                      double extraPosX, double extraPosY, double extraScaleX,
                                      double extraScaleY, double extraRot) {
            const QString mode = paramString(pParams, "mode", "lines");
            const double minDim = std::min(width, height);
            const double count = clamp(evalParamOn(pIdx, pParams, pSpec, "count", 18.0f), 1.0f, 96.0f);
            const double thickness =
                std::max(1.0, static_cast<double>(evalParamOn(pIdx, pParams, pSpec, "thickness", 0.02f)) *
                                  minDim);
            const double spacing =
                std::max(2.0, static_cast<double>(evalParamOn(pIdx, pParams, pSpec, "spacing", 0.08f)) *
                                  minDim);
            const double rotation = evalParamOn(pIdx, pParams, pSpec, "angle", 45.0f) +
                                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * 360.0 +
                                    static_cast<double>(clipXform.rotationDeg) + extraRot;
            const double backdrop =
                clamp(evalParamOn(pIdx, pParams, pSpec, "backdrop_opacity", 0.0f), 0.0f, 1.0f);
            if (backdrop > 0.001) {
                QColor background = paramColor(pParams, "background", "#000000");
                background.setAlphaF(backdrop);
                // Backdrop always fills the full uncropped canvas, never a shrunken box!
                painter.fillRect(fullRect, background);
            }
            const double cx = width * 0.5 + clipXform.posXNorm * width + extraPosX;
            const double cy = height * 0.5 + clipXform.posYNorm * height + extraPosY;
            const double sx = static_cast<double>(clipXform.scaleX) * extraScaleX;
            const double sy = static_cast<double>(clipXform.scaleY) * extraScaleY;
            const double avgScale = std::max(0.05, (std::fabs(sx) + std::fabs(sy)) * 0.5);

            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, thickness * avgScale < 3.5);
            const QColor baseColor = paramColor(pParams, "color", "#80FFD2");
            QPen pen(baseColor);
            pen.setWidthF(thickness);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.translate(cx, cy);
            painter.scale(sx, sy);

            if (mode == QStringLiteral("lines")) {
                painter.rotate(rotation);
                const double span = std::hypot(width, height) / std::max(0.15, avgScale) * 1.5;
                for (int i = 0; i < static_cast<int>(count); ++i) {
                    const double offset = (i - (count - 1.0) * 0.5) * spacing;
                    painter.drawLine(QPointF(-span, offset), QPointF(span, offset));
                }
            } else if (mode == QStringLiteral("rings")) {
                // Keep all concentric rings inside the circular safe radius (minDim * 0.44)
                // so no ring is ever sliced flat by the top or bottom 16:9 frame edge.
                const double maxRadius = minDim * 0.44;
                const double effSpacing = std::min(spacing, maxRadius / std::max(1.0, count));
                const double phase = std::fmod(
                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * effSpacing * 4.0,
                    effSpacing);
                for (int i = 0; i < static_cast<int>(count); ++i) {
                    const double radius = (i + 0.5) * effSpacing + phase;
                    if (radius > maxRadius * 1.06) continue;
                    if (radius > maxRadius * 0.85) {
                        QColor faded = baseColor;
                        const double fade = std::clamp(
                            (maxRadius * 1.06 - radius) / (maxRadius * 0.21), 0.0, 1.0);
                        faded.setAlphaF(baseColor.alphaF() * fade);
                        QPen fPen = pen;
                        fPen.setColor(faded);
                        painter.setPen(fPen);
                    } else {
                        painter.setPen(pen);
                    }
                    painter.drawEllipse(QPointF(0, 0), radius, radius);
                }
            } else {
                const double maxRadius = minDim * 0.44;
                const double turns = std::max(1.0, count / 6.0);
                const int steps = static_cast<int>(std::max(40.0, turns * 110.0));
                QPainterPath path;
                const double phase =
                    time * evalParamOn(pIdx, pParams, pSpec, "speed", 0.05f) * 6.28318 +
                    rotation * 3.14159265 / 180.0;
                const double outerR = std::min(maxRadius, spacing * count * 0.5);
                for (int i = 0; i <= steps; ++i) {
                    const double t = static_cast<double>(i) / steps;
                    const double angle = t * turns * 6.28318 + phase;
                    const double radius = t * outerR;
                    const QPointF point(std::cos(angle) * radius, std::sin(angle) * radius);
                    if (i == 0) path.moveTo(point); else path.lineTo(point);
                }
                painter.drawPath(path);
            }
            painter.restore();
            painter.setRenderHint(QPainter::Antialiasing, true);
        };

        const auto nodeStart = std::chrono::steady_clock::now();

        if (node.type == "output") {
            const QImage input = inputImage("in");
            result = input.isNull() ? lazyEmpty() : input;
            images[node.id] = result;
            foundOutput = true;
            continue;
        }

        QImage output;
        if (node.type == "testcard") {
            output = cachedTestCard(width, height, paramColor(params, "line", "#80FFD2"),
                                    paramColor(params, "background", "#0A0B0C"),
                                    paramBool(params, "bars", true),
                                    paramBool(params, "grid", true),
                                    paramBool(params, "circles", true));
        } else if (node.type == "hypercube") {
            HyperCubeSettings cube;
            cube.rot3dX = evalParam("rot3d_x", 190.0f);
            cube.rot3dY = evalParam("rot3d_y", -70.0f);
            cube.rot3dZ = evalParam("rot3d_z", 160.0f);
            cube.hyperX = evalParam("hyper_x", 180.0f);
            cube.hyperY = evalParam("hyper_y", 490.0f);
            cube.hyperZ = evalParam("hyper_z", 120.0f);
            cube.speed = evalParam("speed", 1.0f);
            cube.distance = evalParam("distance", 4.2f);
            cube.scale = evalParam("scale", 100.0f);
            cube.lineWidth = evalParam("line_width", 2.0f);
            cube.faceAlpha = evalParam("face_alpha", 0.73f);
            cube.glow = evalParam("glow", 0.45f);
            cube.edges = paramBool(params, "edges", true);
            cube.faces = paramBool(params, "faces", true);
            cube.dots = paramBool(params, "dots", false);
            cube.bpmSync = paramBool(params, "bpm_sync", false);
            cube.color = paramColor(params, "color", "#5DFF00");
            cube.backdrop = paramColor(params, "backdrop", "#000000");
            cube.backdropOpacity = evalParam("backdrop_opacity", 0.0f);
            output = renderHyperCube(cube, time, beat, width, height);
        } else if (node.type == "text") {
            TypographySettings type;
            type.text = paramString(params, "text", "RONA");
            type.font = paramString(params, "font", "Segoe UI");
            type.size = evalParam("size", 140.0f);
            type.weight = evalParam("weight", 700.0f);
            type.tracking = evalParam("tracking", 0.0f);
            type.leading = evalParam("leading", 1.05f);
            const QString align = paramString(params, "align", "center");
            type.align = align == QStringLiteral("left")
                             ? 0
                             : align == QStringLiteral("right") ? 2 : 1;
            type.fill = paramColor(params, "fill", "#FFFFFF");
            static const char* kMotions[] = {"none", "stagger",  "typewriter", "wave",
                                             "jitter", "marquee", "flip",   "orbit"};
            const QString motion = paramString(params, "motion", "none");
            type.motion = 0;
            for (int i = 0; i < 8; ++i)
                if (motion == QLatin1String(kMotions[i])) {
                    type.motion = i;
                    break;
                }
            type.speed = evalParam("speed", 0.6f);
            type.stagger = evalParam("stagger", 0.35f);
            type.amount = evalParam("amount", 40.0f);
            type.bpmSync = paramBool(params, "bpm_sync", false);
            output = renderTypography(type, time, beat, width, height);
        } else if (node.type == "particle_morph") {
            ParticleMorphSettings settings;
            settings.count = static_cast<int>(
                std::lround(evalParam("particles", 7000.0f)));
            settings.size = evalParam("size", 2.2f);
            settings.blow = evalParam("blow", 80.0f);
            settings.kick = evalParam("kick", 99.0f);
            settings.gather = evalParam("gather", 33.0f);
            settings.depth = evalParam("depth", 80.0f);
            settings.angle = evalParam("angle", 99.0f);
            settings.nearest =
                paramString(params, "travel", "nearest") != QStringLiteral("new_place");
            settings.speed = evalParam("speed", 0.16f);
            settings.glow = evalParam("glow", 0.45f);
            settings.trackers = paramBool(params, "trackers", true);
            settings.hairline = paramBool(params, "hairline", true);
            settings.planes = paramBool(params, "planes", true);
            settings.lines = paramBool(params, "lines", true);
            settings.ruler = paramBool(params, "ruler", false);
            settings.dense =
                paramString(params, "density", "dense") != QStringLiteral("sparse");
            settings.tint = paramColor(params, "tint", "#FFFFFF");
            settings.backdrop = paramColor(params, "backdrop", "#000000");
            settings.backdropOpacity =
                evalParam("backdrop_opacity", 0.0f);
            settings.seed = static_cast<uint32_t>(
                std::max(0.0f, evalParam("seed", 7.0f)));
            // An unwired port must stay null so the module can use its built-in targets;
            // an empty frame would read as "a picture with nothing in it".
            auto wiredImage = [&](const char* port) -> QImage {
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt == compiled.inputs.end()) return QImage();
                if (nodeIt->second.find(port) == nodeIt->second.end()) return QImage();
                return inputImage(port);
            };
            const auto morphStart = std::chrono::steady_clock::now();
            output = renderParticleMorph(settings, wiredImage("a"),
                                         wiredImage("b"), time, width, height);
            static const bool logTiming = std::getenv("RONA_NODES_DEBUG") != nullptr;
            if (logTiming) {
                const auto morphEnd = std::chrono::steady_clock::now();
                std::fprintf(stderr, "particle-morph %.1f ms grains=%d\n",
                             std::chrono::duration<double, std::milli>(morphEnd - morphStart)
                                 .count(),
                             settings.count);
            }
        } else {
            output = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
            if (node.type != "solid" && node.type != "gradient" &&
                node.type != "checker" && node.type != "strobe") {
                output.fill(Qt::transparent);
            }
            QPainter painter(&output);
            painter.setRenderHint(QPainter::Antialiasing, true);

            if (node.type == "solid") {
                painter.fillRect(output.rect(), paramColor(params, "color", "#80FFD2"));
            } else if (node.type == "gradient") {
                const double angle = evalParam("angle", 0.0f) * 3.14159265358979 / 180.0;
                const double dx = std::cos(angle) * width * 0.5;
                const double dy = std::sin(angle) * height * 0.5;
                QLinearGradient gradient(width * 0.5 - dx, height * 0.5 - dy,
                                         width * 0.5 + dx, height * 0.5 + dy);
                gradient.setColorAt(0.0, paramColor(params, "color_a", "#101314"));
                gradient.setColorAt(1.0, paramColor(params, "color_b", "#80FFD2"));
                painter.fillRect(output.rect(), gradient);
            } else if (node.type == "noise") {
                const float scale = clamp(evalParam("scale", 1.0f), 0.05f, 8.0f);
                const float speed = evalParam("speed", 0.2f);
                const int tileSize = std::max(8, static_cast<int>(256.0f * scale));
                const double offset =
                    std::fmod(time * speed * 60.0, static_cast<double>(tileSize));
                const QColor tint = paramColor(params, "tint", "#FFFFFF");
                if (!noiseTile.isNull()) {
                    QBrush brush(noiseTile);
                    brush.setTransform(QTransform::fromTranslate(-offset, -offset));
                    painter.fillRect(output.rect(), brush);
                    if (tint != QColor("#FFFFFF")) {
                        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                        painter.fillRect(output.rect(), tint);
                    }
                }
            } else if (node.type == "shape") {
                paintVectorShape(painter, index, params, spec, 0.0, 0.0, 1.0, 1.0, 0.0);
            } else if (node.type == "transform") {
                const double posX = evalParam("pos_x", 0.0f) * width / 100.0;
                const double posY = evalParam("pos_y", 0.0f) * height / 100.0;
                const double scale =
                    clamp(evalParam("scale", 100.0f), 0.0f, 400.0f) / 100.0;
                const double rotation = evalParam("rotation", 0.0f);

                // If the upstream node is a vector Shape or Pattern, render it directly in
                // vector space with (posX, posY, scale, rotation) so scaling/rotating never
                // crops against an intermediate bitmap frame boundary!
                bool handledVector = false;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cableIt = nodeIt->second.find("in");
                    if (cableIt != nodeIt->second.end() && cableIt->second < graph.nodes.size()) {
                        const size_t srcIdx = cableIt->second;
                        const core::NodeGraphNode& srcNode = graph.nodes[srcIdx];
                        const NodeTypeSpec* srcSpec = core::findNodeType(srcNode.type);
                        if (srcNode.type == "shape") {
                            paintVectorShape(painter, srcIdx, srcNode.params, srcSpec, posX, posY,
                                             scale, scale, rotation);
                            handledVector = true;
                        } else if (srcNode.type == "pattern") {
                            paintVectorPattern(painter, output.rect(), srcIdx, srcNode.params,
                                               srcSpec, posX, posY, scale, scale, rotation);
                            handledVector = true;
                        }
                    }
                }
                if (!handledVector) {
                    const QImage input = inputImage("in");
                    if (!input.isNull()) {
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        painter.translate(width * 0.5 + clipXform.posXNorm * width + posX,
                                          height * 0.5 + clipXform.posYNorm * height + posY);
                        painter.rotate(static_cast<double>(clipXform.rotationDeg) + rotation);
                        painter.scale(static_cast<double>(clipXform.scaleX) * scale,
                                      static_cast<double>(clipXform.scaleY) * scale);
                        painter.drawImage(-width * 0.5, -height * 0.5, input);
                    }
                }
            } else if (node.type == "blend") {
                const QImage a = inputImage("a");
                const QImage b = inputImage("b");
                if (!a.isNull()) painter.drawImage(0, 0, a);
                if (!b.isNull()) {
                    const QString mode = paramString(params, "mode", "normal");
                    if (mode == QStringLiteral("add"))
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    else if (mode == QStringLiteral("screen"))
                        painter.setCompositionMode(QPainter::CompositionMode_Screen);
                    else if (mode == QStringLiteral("multiply"))
                        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
                    painter.setOpacity(clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f));
                    painter.drawImage(0, 0, b);
                }
            } else if (node.type == "image") {
                const QString path = node.data.is_object()
                                         ? QString::fromStdString(
                                               node.data.value("path", std::string()))
                                         : QString();
                const QImage picture = cachedPicture(path);
                if (!picture.isNull()) {
                    const QString fit = paramString(params, "fit", "cover");
                    QRectF target(0, 0, width, height);
                    if (fit != QStringLiteral("stretch")) {
                        const double sx = static_cast<double>(width) / picture.width();
                        const double sy = static_cast<double>(height) / picture.height();
                        const double scale = fit == QStringLiteral("contain")
                                                 ? std::min(sx, sy)
                                                 : std::max(sx, sy);
                        const double w = picture.width() * scale;
                        const double h = picture.height() * scale;
                        target = QRectF((width - w) * 0.5, (height - h) * 0.5, w, h);
                    }
                    painter.setClipRect(output.rect());
                    painter.drawImage(target, picture);
                    painter.setClipping(false);
                }
            } else if (node.type == "checker") {
                const double cells = clamp(evalParam("cells", 8.0f), 2.0f, 64.0f);
                const double cell = std::max(4.0, std::min(width, height) / cells);
                const double scroll =
                    evalParam("offset", 0.0f) * cell +
                    std::fmod(time * evalParam("speed", 0.0f) * cell, cell * 2.0);
                const QColor a = paramColor(params, "color_a", "#0E1012");
                const QColor b = paramColor(params, "color_b", "#80FFD2");
                const int cols = static_cast<int>(std::ceil(width / cell)) + 2;
                const int rows = static_cast<int>(std::ceil(height / cell)) + 2;
                const int startCol = static_cast<int>(std::floor(-scroll / cell)) - 1;
                const int startRow = -1;
                for (int row = 0; row < rows; ++row) {
                    for (int col = 0; col < cols; ++col) {
                        const int cx = startCol + col;
                        const QColor& color = ((cx + startRow + row) & 1) ? b : a;
                        painter.fillRect(QRectF(cx * cell + scroll, (startRow + row) * cell,
                                                cell + 1.0, cell + 1.0),
                                         color);
                    }
                }
            } else if (node.type == "pattern") {
                paintVectorPattern(painter, output.rect(), index, params, spec, 0.0, 0.0, 1.0, 1.0,
                                   0.0);
            } else if (node.type == "strobe") {
                const double division =
                    std::max(1.0, static_cast<double>(evalParam("division", 1.0f)));
                double phase = std::fmod(beat / division, 1.0);
                if (phase < 0.0) phase += 1.0;
                const double duty = clamp(evalParam("duty", 0.25f), 0.01f, 0.99f);
                const double softness = clamp(evalParam("fade", 0.15f), 0.0f, 0.49f);
                double level = phase < duty ? 1.0 : 0.0;
                if (softness > 0.001) {
                    const double rise = std::min(1.0, phase / softness);
                    const double fall = std::min(1.0, std::max(0.0, duty - phase) / softness);
                    level = phase < duty ? std::min(rise, fall) : 0.0;
                }
                if (paramBool(params, "invert", false)) level = 1.0 - level;
                painter.fillRect(output.rect(), paramColor(params, "background", "#000000"));
                QColor flash = paramColor(params, "color", "#FFFFFF");
                flash.setAlphaF(flash.alphaF() * level);
                painter.fillRect(output.rect(), flash);
            } else if (node.type == "audio_ribbon") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "ribbon_3d");
                const int layers =
                    std::clamp(static_cast<int>(std::lround(evalParam("layers", 5.0f))), 1, 12);
                const double amp = clamp(evalParam("amp", 1.0f), 0.1f, 3.0f);
                const double lineW = clamp(evalParam("thickness", 2.2f), 0.5f, 8.0f);
                const double speed = evalParam("speed", 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#B18CFF");

                float audioDrive = 1.0f;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("audio");
                    if (cit != nodeIt->second.end() && cit->second < graph.nodes.size()) {
                        const auto fit = floatOutputs.find(graph.nodes[cit->second].id);
                        if (fit != floatOutputs.end()) {
                            audioDrive = 0.45f + fit->second * 1.45f;
                        }
                    }
                }

                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;
                const double sx = static_cast<double>(clipXform.scaleX);
                const double sy = static_cast<double>(clipXform.scaleY);

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(sx, sy);

                for (int l = 0; l < layers; ++l) {
                    const double lt =
                        (layers > 1) ? static_cast<double>(l) / (layers - 1) : 0.0;
                    QColor c(
                        static_cast<int>(colA.red() + (colB.red() - colA.red()) * lt),
                        static_cast<int>(colA.green() + (colB.green() - colA.green()) * lt),
                        static_cast<int>(colA.blue() + (colB.blue() - colA.blue()) * lt),
                        static_cast<int>(235 * (1.0 - lt * 0.45)));
                    QPen pen(c, lineW);
                    pen.setCapStyle(Qt::RoundCap);
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);

                    QPainterPath path;
                    if (mode == QStringLiteral("lissajous_xy")) {
                        const double radius = std::min(width, height) * 0.36 * amp * audioDrive;
                        const int steps = 160;
                        const double freqX = 3.0 + l * 0.5;
                        const double freqY = 2.0 + l * 0.25;
                        const double ph = time * speed * 2.2 + l * 0.42;
                        for (int s = 0; s <= steps; ++s) {
                            const double u = static_cast<double>(s) / steps * 6.2831853;
                            const double px = std::sin(u * freqX + ph) * radius;
                            const double py = std::cos(u * freqY + ph * 0.7) * radius;
                            if (s == 0) path.moveTo(px, py);
                            else path.lineTo(px, py);
                        }
                    } else {
                        const int steps = 110;
                        const double spanW = width * 0.88;
                        const double yBase = (lt - 0.5) * height * 0.36;
                        const double waveH = height * 0.16 * amp * audioDrive;
                        const double ph = time * speed * 3.5 + l * 0.65;
                        for (int s = 0; s <= steps; ++s) {
                            const double u = static_cast<double>(s) / steps;
                            const double env = std::sin(u * 3.14159265);
                            const double px = (u - 0.5) * spanW;
                            const double py =
                                yBase + (std::sin(u * 12.0 + ph) * 0.65 +
                                         std::cos(u * 23.0 - ph * 1.3) * 0.35) *
                                            waveH * env;
                            if (s == 0) path.moveTo(px, py);
                            else path.lineTo(px, py);
                        }
                    }
                    painter.drawPath(path);
                }
                painter.restore();
            } else if (node.type == "reaction_diffusion") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#101318");
                if (backdrop > 0.001) {
                    QColor bg = colB;
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const double scale = clamp(evalParam("scale", 2.2f), 0.5f, 6.0f);
                const double feed = clamp(evalParam("feed", 0.055f), 0.01f, 0.10f);
                const double kill = clamp(evalParam("kill", 0.062f), 0.03f, 0.08f);
                const double speed = evalParam("speed", 1.0f);
                const double sharp = clamp(evalParam("sharpness", 0.65f), 0.1f, 1.0f);
                const QString preset = paramString(params, "preset", "coral_maze");

                // Procedural Gray-Scott Turing instability field rendered onto a fast sub-grid
                const int gridW = std::clamp(width / 6, 48, 220);
                const int gridH = std::clamp(height / 6, 28, 130);
                QImage rdImg(gridW, gridH, QImage::Format_ARGB32_Premultiplied);
                const double tPhase = time * speed * 1.4 + beat * 0.35;
                const double freqBase = (4.5 + feed * 40.0) * scale;
                const double warpAmt = 1.2 + (kill - 0.03) * 35.0;
                const double sx = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleX)));
                const double sy = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleY)));

                for (int y = 0; y < gridH; ++y) {
                    QRgb* scan = reinterpret_cast<QRgb*>(rdImg.scanLine(y));
                    const double ny =
                        ((static_cast<double>(y) / gridH - 0.5) - clipXform.posYNorm) / sy;
                    for (int x = 0; x < gridW; ++x) {
                        const double nx =
                            ((static_cast<double>(x) / gridW - 0.5) - clipXform.posXNorm) / sx;
                        const double r = std::hypot(nx, ny);
                        // Radial safe fade so pattern never clips harshly at frame boundaries
                        const double safeFade = std::clamp((0.48 - r) / 0.12, 0.0, 1.0);
                        if (safeFade <= 0.001) {
                            scan[x] = 0;
                            continue;
                        }
                        const double wx =
                            nx * freqBase + std::sin(ny * freqBase * 0.8 + tPhase) * warpAmt;
                        const double wy =
                            ny * freqBase + std::cos(nx * freqBase * 0.8 - tPhase * 0.9) * warpAmt;
                        double field = std::sin(wx) * std::cos(wy) +
                                       0.55 * std::sin(wx * 1.7 - wy * 1.3 + tPhase);
                        if (preset == QStringLiteral("mitosis_cells")) {
                            field = std::cos(r * freqBase * 2.4 - tPhase * 2.0) *
                                    std::sin(wx * 1.2) * std::cos(wy * 1.2);
                        } else if (preset == QStringLiteral("pulsing_solitons")) {
                            field = std::sin(r * freqBase * 3.0 - tPhase * 2.5) +
                                    0.5 * std::cos(wx + wy);
                        }
                        const double cell = std::clamp(
                            0.5 + field * (0.4 + sharp * 1.4), 0.0, 1.0) * safeFade;
                        const int a = static_cast<int>(cell * 255.0);
                        const int red = (colA.red() * a) / 255;
                        const int grn = (colA.green() * a) / 255;
                        const int blu = (colA.blue() * a) / 255;
                        scan[x] = qRgba(red, grn, blu, a);
                    }
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(output.rect(), rdImg);
            } else if (node.type == "voronoi") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "plexus_voronoi");
                const int numPts =
                    std::clamp(static_cast<int>(std::lround(evalParam("points", 24.0f))), 6, 64);
                const double reach = clamp(evalParam("reach", 0.28f), 0.08f, 0.65f);
                const double pulse = clamp(evalParam("pulse", 0.25f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.65f);
                const double lineW = clamp(evalParam("line_width", 1.6f), 0.5f, 6.0f);
                const QColor col = paramColor(params, "color", "#80FFD2");
                const QColor accCol = paramColor(params, "accent", "#FF9F0A");

                const double minDim = std::min(width, height);
                const double safeR = minDim * 0.42 * (1.0 + pulse * 0.25);
                const double maxDist = minDim * reach;
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                std::vector<QPointF> pts(static_cast<size_t>(numPts));
                for (int i = 0; i < numPts; ++i) {
                    const double seedA = i * 2.3999632 + 0.5; // Golden angle distribution
                    const double normR = std::sqrt(static_cast<double>(i + 0.5) / numPts);
                    const double orbitA =
                        seedA + time * speed * (0.35 + 0.25 * std::sin(i * 1.7));
                    const double r =
                        safeR * normR * (0.85 + 0.15 * std::sin(time * speed * 1.8 + i));
                    pts[static_cast<size_t>(i)] =
                        QPointF(std::cos(orbitA) * r, std::sin(orbitA) * r);
                }

                // Draw Plexus proximity lines & Voronoi/Delaunay edges
                for (int i = 0; i < numPts; ++i) {
                    for (int j = i + 1; j < numPts; ++j) {
                        const double dx = pts[static_cast<size_t>(i)].x() -
                                          pts[static_cast<size_t>(j)].x();
                        const double dy = pts[static_cast<size_t>(i)].y() -
                                          pts[static_cast<size_t>(j)].y();
                        const double d = std::hypot(dx, dy);
                        if (d < maxDist) {
                            const double alpha = std::clamp(1.0 - d / maxDist, 0.0, 1.0);
                            QColor edgeCol = col;
                            edgeCol.setAlphaF(alpha * 0.85);
                            painter.setPen(QPen(edgeCol, lineW));
                            painter.drawLine(pts[static_cast<size_t>(i)],
                                             pts[static_cast<size_t>(j)]);

                            // Voronoi dual perpendicular bisector segment
                            if (mode == QStringLiteral("plexus_voronoi") ||
                                mode == QStringLiteral("voronoi_cells")) {
                                const QPointF mid =
                                    (pts[static_cast<size_t>(i)] + pts[static_cast<size_t>(j)]) *
                                    0.5;
                                const QPointF perp(-dy * 0.28, dx * 0.28);
                                QColor vCol = accCol;
                                vCol.setAlphaF(alpha * 0.55);
                                painter.setPen(QPen(vCol, lineW * 0.8));
                                painter.drawLine(mid - perp, mid + perp);
                            }
                        }
                    }
                }

                // Draw cellular seed nodes
                painter.setPen(Qt::NoPen);
                for (int i = 0; i < numPts; ++i) {
                    painter.setBrush((i % 3 == 0) ? accCol : col);
                    const double nr = (i % 3 == 0) ? (lineW * 1.9) : (lineW * 1.3);
                    painter.drawEllipse(pts[static_cast<size_t>(i)], nr, nr);
                }
                painter.restore();
            } else if (node.type == "fx_glitch") {
                const QImage src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "rgb_glitch");
                    const float amount = clamp(evalParam("amount", 0.45f), 0.0f, 1.0f);
                    const int freq = std::clamp(
                        static_cast<int>(std::lround(evalParam("frequency", 16.0f))), 2, 64);
                    const float speed = evalParam("speed", 1.0f);
                    const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);

                    if (amount <= 0.005f || mix <= 0.005f) {
                        painter.drawImage(0, 0, src);
                    } else if (mode == QStringLiteral("halftone")) {
                        const int step = std::max(4, std::min(width, height) / freq);
                        for (int y = step / 2; y < height; y += step) {
                            const QRgb* scan = reinterpret_cast<const QRgb*>(
                                src.constScanLine(std::min(y, src.height() - 1)));
                            for (int x = step / 2; x < width; x += step) {
                                const QRgb px = scan[std::min(x, src.width() - 1)];
                                const int a = qAlpha(px);
                                if (a < 8) continue;
                                const double luma =
                                    (0.299 * qRed(px) + 0.587 * qGreen(px) + 0.114 * qBlue(px)) /
                                    255.0;
                                const double rad = (step * 0.55) * luma * (0.4 + amount * 0.8);
                                if (rad > 0.5) {
                                    painter.setPen(Qt::NoPen);
                                    painter.setBrush(QColor::fromRgba(px));
                                    painter.drawEllipse(QPointF(x, y), rad, rad);
                                }
                            }
                        }
                    } else {
                        // Slice displacement + RGB chromatic split glitch
                        const int slices = std::clamp(freq, 4, 48);
                        const int sliceH = std::max(2, height / slices);
                        const int phaseSeed = static_cast<int>(std::floor(time * speed * 14.0));
                        for (int s = 0; s < slices; ++s) {
                            const int y0 = s * sliceH;
                            const int h = std::min(sliceH, height - y0);
                            if (h <= 0) break;
                            const uint32_t hVal =
                                static_cast<uint32_t>((s * 193 + phaseSeed * 97) * 2654435761u);
                            const float rNorm =
                                static_cast<float>(hVal & 0xFFFFu) / 32768.0f - 1.0f;
                            const int shiftX =
                                (std::fabs(rNorm) > (1.0f - amount * 0.75f))
                                    ? static_cast<int>(rNorm * width * 0.12f * amount)
                                    : 0;
                            const QRect sliceRect(0, y0, width, h);
                            painter.drawImage(QPoint(shiftX, y0), src, sliceRect);
                        }
                        if (mode == QStringLiteral("rgb_glitch") ||
                            mode == QStringLiteral("bloom")) {
                            const int rgbOffset =
                                std::max(2, static_cast<int>(width * 0.022f * amount));
                            painter.setCompositionMode(QPainter::CompositionMode_Plus);
                            painter.setOpacity(0.45 * amount * mix);
                            painter.drawImage(QPoint(-rgbOffset, 0), src);
                            painter.drawImage(QPoint(rgbOffset, 0), src);
                            painter.setOpacity(1.0);
                            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                        }
                    }
                }
            } else if (node.type == "trails") {
                const QImage src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "infinite_tunnel");
                    const double decay = clamp(evalParam("decay", 0.78f), 0.1f, 0.96f);
                    const int echoes = std::clamp(
                        static_cast<int>(std::lround(evalParam("echoes", 6.0f))), 2, 12);
                    const double zoomStep = clamp(evalParam("zoom", 92.0f), 70.0f, 130.0f) / 100.0;
                    const double rotStep = evalParam("rotation", 8.0f);
                    const double shiftX = evalParam("shift_x", 0.0f) * width / 100.0;
                    const double shiftY = evalParam("shift_y", 0.0f) * height / 100.0;

                    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                    if (mode == QStringLiteral("rgb_echo") ||
                        mode == QStringLiteral("infinite_tunnel")) {
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    }
                    // Paint deepest echo first, newest input frame last on top
                    for (int e = echoes; e >= 0; --e) {
                        const double op = std::pow(decay, static_cast<double>(e));
                        if (op < 0.015) continue;
                        const double sc = std::pow(zoomStep, static_cast<double>(e));
                        const double rot =
                            rotStep * e +
                            ((mode == QStringLiteral("spiral_vortex")) ? time * 18.0 * (e * 0.2) : 0.0);
                        painter.save();
                        painter.setOpacity(op);
                        painter.translate(width * 0.5 + shiftX * e, height * 0.5 + shiftY * e);
                        if (std::fabs(rot) > 1e-4) painter.rotate(rot);
                        painter.scale(sc, sc);
                        painter.drawImage(-width * 0.5, -height * 0.5, src);
                        painter.restore();
                    }
                    painter.setOpacity(1.0);
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                }
            } else if (node.type == "kaleidoscope") {
                const QImage src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "radial_kaleido");
                    const int segs = std::clamp(
                        static_cast<int>(std::lround(evalParam("segments", 6.0f))), 2, 24);
                    const double baseAngle =
                        evalParam("angle", 0.0f) + time * evalParam("speed", 0.4f) * 45.0;
                    const double zoom = clamp(evalParam("zoom", 110.0f), 50.0f, 250.0f) / 100.0;

                    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                    if (mode == QStringLiteral("quad_mirror")) {
                        const int hw = width / 2;
                        const int hh = height / 2;
                        const QImage quad = src.scaled(hw, hh, Qt::IgnoreAspectRatio,
                                                       Qt::SmoothTransformation);
                        painter.drawImage(0, 0, quad);
                        painter.drawImage(hw, 0, quad.mirrored(true, false));
                        painter.drawImage(0, hh, quad.mirrored(false, true));
                        painter.drawImage(hw, hh, quad.mirrored(true, true));
                    } else {
                        const double sliceDeg = 360.0 / segs;
                        const double rad = std::hypot(width, height) * 0.6;
                        for (int s = 0; s < segs; ++s) {
                            painter.save();
                            painter.translate(width * 0.5, height * 0.5);
                            painter.rotate(s * sliceDeg);

                            QPainterPath wedge;
                            wedge.moveTo(0.0, 0.0);
                            const double halfA = (sliceDeg * 0.52) * 3.14159265 / 180.0;
                            wedge.lineTo(std::cos(-halfA) * rad, std::sin(-halfA) * rad);
                            wedge.lineTo(std::cos(halfA) * rad, std::sin(halfA) * rad);
                            wedge.closeSubpath();
                            painter.setClipPath(wedge);

                            if (s & 1) painter.scale(1.0, -1.0);
                            painter.rotate(baseAngle);
                            painter.scale(zoom, zoom);
                            painter.drawImage(-width * 0.5, -height * 0.5, src);
                            painter.restore();
                        }
                    }
                }
            } else if (node.type == "audio_displace") {
                const QImage src = inputImage("in");
                const QString mode = paramString(params, "mode", "scanline_displace");
                const float amount = clamp(evalParam("amount", 0.55f), 0.0f, 1.5f);
                const int bands =
                    std::clamp(static_cast<int>(std::lround(evalParam("bands", 28.0f))), 8, 64);
                const float speed = evalParam("speed", 1.0f);
                const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#FF2E93");

                float audioDrive = 0.65f;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("audio");
                    if (cit != nodeIt->second.end() && cit->second < graph.nodes.size()) {
                        const auto fit = floatOutputs.find(graph.nodes[cit->second].id);
                        if (fit != floatOutputs.end()) audioDrive = 0.35f + fit->second * 1.4f;
                    }
                }

                if (mode == QStringLiteral("scanline_displace") && !src.isNull()) {
                    const int rowH = std::max(2, height / bands);
                    for (int y = 0; y < height; y += rowH) {
                        const int h = std::min(rowH, height - y);
                        const double u = static_cast<double>(y) / height;
                        const double wave = std::sin(u * 18.0 + time * speed * 6.0) * 0.65 +
                                            std::cos(u * 37.0 - beat * 3.14159) * 0.35;
                        const int dx =
                            static_cast<int>(wave * width * 0.09 * amount * audioDrive * mix);
                        painter.drawImage(QPoint(dx, y), src, QRect(0, y, width, h));
                    }
                } else if (mode == QStringLiteral("radial_shockwave") && !src.isNull()) {
                    painter.drawImage(0, 0, src);
                    const double pulse = 1.0 + 0.14 * amount * audioDrive *
                                                   std::exp(-std::fmod(beat, 1.0) * 3.5);
                    painter.save();
                    painter.setOpacity(0.55 * mix);
                    painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    painter.translate(width * 0.5, height * 0.5);
                    painter.scale(pulse, pulse);
                    painter.drawImage(-width * 0.5, -height * 0.5, src);
                    painter.restore();
                } else {
                    // Radial EQ Bars or Waterfall Spectrogram
                    if (!src.isNull()) painter.drawImage(0, 0, src);
                    const double cx = width * 0.5 + clipXform.posXNorm * width;
                    const double cy = height * 0.5 + clipXform.posYNorm * height;
                    const double minDim = std::min(width, height);
                    painter.save();
                    painter.translate(cx, cy);
                    painter.scale(clipXform.scaleX, clipXform.scaleY);

                    if (mode == QStringLiteral("radial_eq_bars")) {
                        const double innerR = minDim * 0.16;
                        const double maxBar = minDim * 0.24 * amount * audioDrive;
                        for (int b = 0; b < bands; ++b) {
                            const double t = static_cast<double>(b) / bands;
                            const double ang = t * 6.2831853 + time * speed * 0.4;
                            const double spec =
                                std::fabs(std::sin(b * 0.55 + time * speed * 4.5)) *
                                std::exp(-t * 0.8);
                            const double r1 = innerR + spec * maxBar;
                            QColor bc(static_cast<int>(colA.red() + (colB.red() - colA.red()) * t),
                                      static_cast<int>(colA.green() + (colB.green() - colA.green()) * t),
                                      static_cast<int>(colA.blue() + (colB.blue() - colA.blue()) * t),
                                      static_cast<int>(235 * mix));
                            painter.setPen(QPen(bc, std::max(2.0, minDim * 0.012), Qt::SolidLine,
                                                Qt::RoundCap));
                            painter.drawLine(QPointF(std::cos(ang) * innerR, std::sin(ang) * innerR),
                                             QPointF(std::cos(ang) * r1, std::sin(ang) * r1));
                        }
                    } else {
                        // Waterfall 3D horizon spectrum rows
                        const int rows = 10;
                        const double spanW = width * 0.80;
                        for (int r = 0; r < rows; ++r) {
                            const double rt = static_cast<double>(r) / (rows - 1);
                            const double yOff = (rt - 0.5) * height * 0.52;
                            const double persp = 0.55 + rt * 0.45;
                            QPainterPath wf;
                            for (int b = 0; b <= bands; ++b) {
                                const double u = static_cast<double>(b) / bands;
                                const double px = (u - 0.5) * spanW * persp;
                                const double peak =
                                    std::pow(std::fabs(std::sin(u * 9.0 + time * speed * 3.0 - r * 0.45)),
                                             2.0) *
                                    std::sin(u * 3.14159) * (height * 0.16 * amount * audioDrive);
                                const double py = yOff - peak;
                                if (b == 0) wf.moveTo(px, py);
                                else wf.lineTo(px, py);
                            }
                            QColor lc(static_cast<int>(colB.red() + (colA.red() - colB.red()) * rt),
                                      static_cast<int>(colB.green() + (colA.green() - colB.green()) * rt),
                                      static_cast<int>(colB.blue() + (colA.blue() - colB.blue()) * rt),
                                      static_cast<int>(220 * (0.35 + 0.65 * rt) * mix));
                            painter.setPen(QPen(lc, 2.0));
                            painter.setBrush(Qt::NoBrush);
                            painter.drawPath(wf);
                        }
                    }
                    painter.restore();
                }
            } else if (node.type == "parametric_3d") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString shape = paramString(params, "shape", "torus_knot");
                const double pWind = std::max<double>(1.0, std::round(evalParam("p_wind", 3.0f)));
                const double qWind = std::max<double>(1.0, std::round(evalParam("q_wind", 5.0f)));
                const double morph = clamp(evalParam("morph", 0.45f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.8f);
                const double rx = (evalParam("rot_x", 35.0f) + time * speed * 22.0) * 3.14159265 / 180.0;
                const double ry = (evalParam("rot_y", 25.0f) + time * speed * 36.0) * 3.14159265 / 180.0;
                const double sc = clamp(evalParam("scale", 100.0f), 20.0f, 200.0f) / 100.0;
                const double lw = clamp(evalParam("line_width", 1.8f), 0.5f, 6.0f);
                const QColor col1 = paramColor(params, "color", "#80FFD2");
                const QColor col2 = paramColor(params, "secondary_color", "#B18CFF");

                const double cosX = std::cos(rx), sinX = std::sin(rx);
                const double cosY = std::cos(ry), sinY = std::sin(ry);
                const double unitR = std::min(width, height) * 0.24 * sc;
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                auto project3D = [&](double x, double y, double z, double& depthOut) -> QPointF {
                    const double x1 = x * cosY + z * sinY;
                    const double z1 = -x * sinY + z * cosY;
                    const double y2 = y * cosX - z1 * sinX;
                    const double z2 = y * sinX + z1 * cosX;
                    const double persp = 3.6 / std::max(0.8, 3.6 + z2 * 0.65);
                    depthOut = std::clamp((z2 + 1.8) / 3.6, 0.0, 1.0);
                    return QPointF(x1 * unitR * persp, y2 * unitR * persp);
                };

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                if (shape == QStringLiteral("gerstner_ocean")) {
                    const int gridN = 18;
                    std::vector<std::vector<QPointF>> proj(gridN, std::vector<QPointF>(gridN));
                    for (int gz = 0; gz < gridN; ++gz) {
                        const double nz = (static_cast<double>(gz) / (gridN - 1) - 0.5) * 2.4;
                        for (int gx = 0; gx < gridN; ++gx) {
                            const double nx = (static_cast<double>(gx) / (gridN - 1) - 0.5) * 2.4;
                            const double ph1 = nx * pWind + time * speed * 2.5;
                            const double ph2 = nz * qWind - time * speed * 1.9;
                            const double dispX = nx - 0.12 * morph * std::sin(ph1);
                            const double dispY =
                                (std::cos(ph1) * 0.55 + std::sin(ph2) * 0.45) * 0.42 * morph;
                            double d = 0.5;
                            proj[gz][gx] = project3D(dispX, -dispY, nz, d);
                        }
                    }
                    for (int gz = 0; gz < gridN; ++gz) {
                        const double t = static_cast<double>(gz) / (gridN - 1);
                        QColor lc(static_cast<int>(col2.red() + (col1.red() - col2.red()) * t),
                                  static_cast<int>(col2.green() + (col1.green() - col2.green()) * t),
                                  static_cast<int>(col2.blue() + (col1.blue() - col2.blue()) * t),
                                  215);
                        painter.setPen(QPen(lc, lw));
                        for (int gx = 0; gx + 1 < gridN; ++gx) {
                            painter.drawLine(proj[gz][gx], proj[gz][gx + 1]);
                            if (gz + 1 < gridN) painter.drawLine(proj[gz][gx], proj[gz + 1][gx]);
                        }
                    }
                } else {
                    // Torus Knot (p, q), Mobius Strip, or 3D Supershape ribbon rings
                    const int steps = 220;
                    const int strands = (shape == QStringLiteral("mobius_strip")) ? 5 : 3;
                    for (int st = 0; st < strands; ++st) {
                        const double vOff = (st - (strands - 1) * 0.5) * 0.22;
                        QPointF prev;
                        for (int i = 0; i <= steps; ++i) {
                            const double u = (static_cast<double>(i) / steps) * 6.2831853;
                            double x = 0.0, y = 0.0, z = 0.0;
                            if (shape == QStringLiteral("mobius_strip")) {
                                const double halfU = u * 0.5;
                                const double r = 1.25 + vOff * std::cos(halfU) * (0.6 + morph);
                                x = r * std::cos(u);
                                y = r * std::sin(u);
                                z = vOff * std::sin(halfU) * (0.8 + morph);
                            } else if (shape == QStringLiteral("supershape_3d")) {
                                const double m = std::max(2.0, pWind * 2.0);
                                const double r1 = 0.8 + 0.45 * morph * std::cos(m * u * 0.5);
                                const double phi = vOff * 3.2 + time * speed * 0.5;
                                x = r1 * std::cos(u) * std::cos(phi);
                                y = r1 * std::sin(u) * std::cos(phi);
                                z = r1 * std::sin(phi);
                            } else {
                                // Torus Knot (p, q)
                                const double r = 0.95 + (0.32 + 0.25 * morph) * std::cos(qWind * u);
                                x = r * std::cos(pWind * u) + vOff * 0.35 * std::cos(qWind * u);
                                y = r * std::sin(pWind * u) + vOff * 0.35 * std::sin(qWind * u);
                                z = (0.38 + 0.25 * morph) * std::sin(qWind * u);
                            }
                            double depth = 0.5;
                            const QPointF pt = project3D(x, y, z, depth);
                            if (i > 0) {
                                QColor segCol(
                                    static_cast<int>(col1.red() + (col2.red() - col1.red()) * depth),
                                    static_cast<int>(col1.green() + (col2.green() - col1.green()) * depth),
                                    static_cast<int>(col1.blue() + (col2.blue() - col1.blue()) * depth),
                                    static_cast<int>(240 * (1.0 - depth * 0.35)));
                                painter.setPen(QPen(segCol, lw));
                                painter.drawLine(prev, pt);
                            }
                            prev = pt;
                        }
                    }
                }
                painter.restore();
            } else if (node.type == "lsystem") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                if (backdrop > 0.001) {
                    QColor bg = paramColor(params, "background", "#08090C");
                    bg.setAlphaF(backdrop);
                    painter.fillRect(output.rect(), bg);
                }
                const QString mode = paramString(params, "mode", "fractal_tree");
                const int depthMax =
                    std::clamp(static_cast<int>(std::lround(evalParam("iterations", 5.0f))), 1, 6);
                const double branchDeg = evalParam("angle", 28.0f);
                const double growth = clamp(evalParam("growth", 0.85f), 0.1f, 1.5f);
                const int sym =
                    std::clamp(static_cast<int>(std::lround(evalParam("symmetry", 4.0f))), 1, 12);
                const double speed = evalParam("speed", 0.65f);
                const double lw = clamp(evalParam("line_width", 1.8f), 0.5f, 6.0f);
                const QColor trunkCol = paramColor(params, "color", "#80FFD2");
                const QColor tipCol = paramColor(params, "tip_color", "#FF9F0A");

                const double minDim = std::min(width, height);
                const double cx = width * 0.5 + clipXform.posXNorm * width;
                const double cy = height * 0.5 + clipXform.posYNorm * height;

                painter.save();
                painter.translate(cx, cy);
                if (std::fabs(clipXform.rotationDeg) > 1e-4f)
                    painter.rotate(clipXform.rotationDeg);
                painter.scale(clipXform.scaleX, clipXform.scaleY);

                if (mode == QStringLiteral("gielis_supershape")) {
                    // Gielis 2D Superformula: r(phi) = (|cos(m*phi/4)|^n2 + |sin(m*phi/4)|^n3)^(-1/n1)
                    const double m = std::max(2.0, static_cast<double>(sym * 2));
                    const double n1 = std::max(0.35, branchDeg / 25.0);
                    const double n2 = 0.7 + 0.6 * std::sin(time * speed * 1.4);
                    const double n3 = 0.7 + 0.6 * std::cos(time * speed * 1.1);
                    const double baseR = minDim * 0.24 * growth;
                    const int rings = std::clamp(depthMax, 1, 5);
                    for (int rIdx = 0; rIdx < rings; ++rIdx) {
                        const double rt = static_cast<double>(rIdx + 1) / rings;
                        QPainterPath sf;
                        const int steps = 240;
                        for (int i = 0; i <= steps; ++i) {
                            const double phi = (static_cast<double>(i) / steps) * 6.2831853 +
                                               time * speed * 0.35 * (rIdx & 1 ? -1.0 : 1.0);
                            const double t1 = std::pow(std::fabs(std::cos(m * phi * 0.25)), n2);
                            const double t2 = std::pow(std::fabs(std::sin(m * phi * 0.25)), n3);
                            const double r =
                                std::min(minDim * 0.44,
                                         baseR * rt * std::pow(std::max(0.08, t1 + t2), -1.0 / n1));
                            const QPointF pt(std::cos(phi) * r, std::sin(phi) * r);
                            if (i == 0) sf.moveTo(pt);
                            else sf.lineTo(pt);
                        }
                        QColor rc(
                            static_cast<int>(trunkCol.red() + (tipCol.red() - trunkCol.red()) * rt),
                            static_cast<int>(trunkCol.green() + (tipCol.green() - trunkCol.green()) * rt),
                            static_cast<int>(trunkCol.blue() + (tipCol.blue() - trunkCol.blue()) * rt),
                            225);
                        painter.setPen(QPen(rc, lw));
                        painter.setBrush(Qt::NoBrush);
                        painter.drawPath(sf);
                    }
                } else {
                    // Recursive L-System branching with radial symmetry
                    const double sway = std::sin(time * speed * 2.0) * 6.0;
                    const double baseLen = minDim * 0.13 * growth;
                    auto drawBranch = [&](auto& self, QPointF p0, double angleDeg, double len,
                                          int depth) -> void {
                        if (depth <= 0 || len < 1.5) return;
                        const double rad = angleDeg * 3.14159265 / 180.0;
                        const QPointF p1(p0.x() + std::cos(rad) * len,
                                         p0.y() + std::sin(rad) * len);
                        const double dt =
                            1.0 - static_cast<double>(depth) / std::max(1, depthMax);
                        QColor bc(
                            static_cast<int>(trunkCol.red() + (tipCol.red() - trunkCol.red()) * dt),
                            static_cast<int>(trunkCol.green() + (tipCol.green() - trunkCol.green()) * dt),
                            static_cast<int>(trunkCol.blue() + (tipCol.blue() - trunkCol.blue()) * dt),
                            230);
                        painter.setPen(QPen(bc, std::max(0.7, lw * (1.0 - dt * 0.55)),
                                            Qt::SolidLine, Qt::RoundCap));
                        painter.drawLine(p0, p1);

                        const double nextLen = len * 0.72;
                        const double jitter =
                            (mode == QStringLiteral("lightning_arc"))
                                ? std::sin(depth * 3.7 + time * speed * 12.0) * 18.0
                                : sway;
                        self(self, p1, angleDeg - branchDeg + jitter, nextLen, depth - 1);
                        self(self, p1, angleDeg + branchDeg + jitter, nextLen, depth - 1);
                        if (mode == QStringLiteral("crystal_snowflake") && depth > 2) {
                            self(self, p1, angleDeg, nextLen * 0.85, depth - 2);
                        }
                    };

                    const int arms = (mode == QStringLiteral("fractal_tree") && sym <= 1) ? 1 : sym;
                    for (int a = 0; a < arms; ++a) {
                        const double startDeg =
                            (arms == 1) ? -90.0 : (a * 360.0 / arms + time * speed * 12.0);
                        const QPointF root =
                            (arms == 1) ? QPointF(0.0, minDim * 0.34) : QPointF(0.0, 0.0);
                        drawBranch(drawBranch, root, startDeg, baseLen, depthMax);
                    }
                }
                painter.restore();
            } else if (node.type == "metaballs") {
                const double backdrop = clamp(evalParam("backdrop_opacity", 0.0f), 0.0f, 1.0f);
                const QColor colA = paramColor(params, "color_a", "#80FFD2");
                const QColor colB = paramColor(params, "color_b", "#B18CFF");
                if (backdrop > 0.001) {
                    painter.fillRect(output.rect(), QColor(8, 9, 12, static_cast<int>(backdrop * 255)));
                }
                const int numBlobs =
                    std::clamp(static_cast<int>(std::lround(evalParam("blobs", 7.0f))), 2, 14);
                const double blobR = clamp(evalParam("radius", 0.45f), 0.1f, 1.0f) * 0.14;
                const double thresh = clamp(evalParam("threshold", 0.52f), 0.2f, 0.9f);
                const double spread = clamp(evalParam("spread", 0.55f), 0.1f, 1.0f) * 0.28;
                const double pulse = clamp(evalParam("pulse", 0.30f), 0.0f, 1.0f);
                const double speed = evalParam("speed", 0.85f);
                const bool outlineOnly = paramBool(params, "outline_only", false);

                struct BlobCenter {
                    double x = 0.0;
                    double y = 0.0;
                    double r2 = 0.01;
                };
                std::vector<BlobCenter> blobs(static_cast<size_t>(numBlobs));
                const double rScale = blobR * (1.0 + pulse * 0.30);
                for (int b = 0; b < numBlobs; ++b) {
                    const double a1 = time * speed * (0.7 + b * 0.19) + b * 1.85;
                    const double a2 = time * speed * (0.55 + b * 0.23) + b * 2.4;
                    blobs[static_cast<size_t>(b)].x = std::cos(a1) * spread;
                    blobs[static_cast<size_t>(b)].y = std::sin(a2) * spread;
                    const double rb = rScale * (0.75 + 0.35 * (b % 3) * 0.5);
                    blobs[static_cast<size_t>(b)].r2 = rb * rb;
                }

                const int gridW = std::clamp(width / 5, 56, 240);
                const int gridH = std::clamp(height / 5, 32, 140);
                QImage mbImg(gridW, gridH, QImage::Format_ARGB32_Premultiplied);
                const double aspect = static_cast<double>(width) / std::max(1, height);
                const double sx = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleX)));
                const double sy = std::max(0.15, static_cast<double>(std::fabs(clipXform.scaleY)));
                const double invThresh = 1.0 / std::max(0.05, 1.5 - thresh);

                for (int y = 0; y < gridH; ++y) {
                    QRgb* scan = reinterpret_cast<QRgb*>(mbImg.scanLine(y));
                    const double py =
                        ((static_cast<double>(y) / gridH - 0.5) - clipXform.posYNorm) / sy;
                    for (int x = 0; x < gridW; ++x) {
                        const double px =
                            (((static_cast<double>(x) / gridW - 0.5) - clipXform.posXNorm) / sx) *
                            aspect;
                        double field = 0.0;
                        for (const BlobCenter& bc : blobs) {
                            const double dx = px - bc.x;
                            const double dy = py - bc.y;
                            field += bc.r2 / (dx * dx + dy * dy + 0.0008);
                        }
                        if (field < invThresh) {
                            scan[x] = 0;
                            continue;
                        }
                        const double norm = std::clamp((field - invThresh) * 0.65, 0.0, 1.0);
                        double alpha = std::clamp(norm * 3.5, 0.0, 1.0);
                        if (outlineOnly) {
                            const double ring = std::fabs(std::sin(norm * 12.0));
                            alpha *= (norm < 0.22 || ring > 0.85) ? 1.0 : 0.08;
                        }
                        const int a = static_cast<int>(alpha * 255.0);
                        const int r = static_cast<int>(
                            ((colB.red() + (colA.red() - colB.red()) * norm) * a) / 255.0);
                        const int g = static_cast<int>(
                            ((colB.green() + (colA.green() - colB.green()) * norm) * a) / 255.0);
                        const int b = static_cast<int>(
                            ((colB.blue() + (colA.blue() - colB.blue()) * norm) * a) / 255.0);
                        scan[x] = qRgba(r, g, b, a);
                    }
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(output.rect(), mbImg);
            } else if (node.type == "color_map") {
                const QImage src = inputImage("in");
                if (!src.isNull()) {
                    const QString mode = paramString(params, "mode", "gradient_map");
                    const QColor shCol = paramColor(params, "shadow_color", "#0A0D14");
                    const QColor midCol = paramColor(params, "mid_color", "#B18CFF");
                    const QColor hiCol = paramColor(params, "highlight_color", "#80FFD2");
                    const QColor keyCol = paramColor(params, "key_color", "#00FF00");
                    const float thresh = clamp(evalParam("threshold", 0.35f), 0.0f, 1.0f);
                    const float soft = clamp(evalParam("softness", 0.15f), 0.01f, 0.5f);
                    const bool inv = paramBool(params, "invert", false);
                    const float mix = clamp(evalParam("mix", 1.0f), 0.0f, 1.0f);

                    QImage graded = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    const int gw = graded.width();
                    const int gh = graded.height();

                    // Precompute 256-entry RGB lookup table for ultra-fast Gradient Map / Duotone / Solarize
                    std::array<QRgb, 256> lut{};
                    for (int i = 0; i < 256; ++i) {
                        float t = static_cast<float>(i) / 255.0f;
                        if (inv) t = 1.0f - t;
                        if (mode == QStringLiteral("solarize")) {
                            t = std::fabs(std::sin(t * 3.14159265f * (1.5f + thresh * 3.0f)));
                        }
                        int r = 0, g = 0, b = 0;
                        if (mode == QStringLiteral("duotone_neon")) {
                            r = static_cast<int>(shCol.red() + (hiCol.red() - shCol.red()) * t);
                            g = static_cast<int>(shCol.green() + (hiCol.green() - shCol.green()) * t);
                            b = static_cast<int>(shCol.blue() + (hiCol.blue() - shCol.blue()) * t);
                        } else {
                            if (t < 0.5f) {
                                const float u = t * 2.0f;
                                r = static_cast<int>(shCol.red() + (midCol.red() - shCol.red()) * u);
                                g = static_cast<int>(shCol.green() + (midCol.green() - shCol.green()) * u);
                                b = static_cast<int>(shCol.blue() + (midCol.blue() - shCol.blue()) * u);
                            } else {
                                const float u = (t - 0.5f) * 2.0f;
                                r = static_cast<int>(midCol.red() + (hiCol.red() - midCol.red()) * u);
                                g = static_cast<int>(midCol.green() + (hiCol.green() - midCol.green()) * u);
                                b = static_cast<int>(midCol.blue() + (hiCol.blue() - midCol.blue()) * u);
                            }
                        }
                        lut[static_cast<size_t>(i)] = qRgb(r, g, b);
                    }

                    const bool isLumaKey = (mode == QStringLiteral("luma_key"));
                    const bool isChromaKey = (mode == QStringLiteral("chroma_key"));
                    const float kr = keyCol.redF(), kg = keyCol.greenF(), kb = keyCol.blueF();

                    for (int y = 0; y < gh; ++y) {
                        QRgb* scan = reinterpret_cast<QRgb*>(graded.scanLine(y));
                        for (int x = 0; x < gw; ++x) {
                            const QRgb px = scan[x];
                            const int a = qAlpha(px);
                            if (a == 0) continue;
                            const int pr = (qRed(px) * 255) / a;
                            const int pg = (qGreen(px) * 255) / a;
                            const int pb = (qBlue(px) * 255) / a;
                            const int luma = (77 * pr + 150 * pg + 29 * pb) >> 8;

                            if (isLumaKey || isChromaKey) {
                                float metric = 0.0f;
                                if (isLumaKey) {
                                    metric = static_cast<float>(luma) / 255.0f;
                                } else {
                                    const float dr = (pr / 255.0f) - kr;
                                    const float dg = (pg / 255.0f) - kg;
                                    const float db = (pb / 255.0f) - kb;
                                    metric = std::sqrt(dr * dr + dg * dg + db * db) * 0.58f;
                                }
                                float mask = std::clamp((metric - thresh) / soft, 0.0f, 1.0f);
                                if (inv) mask = 1.0f - mask;
                                mask = (1.0f - mix) + mask * mix;
                                const int na = static_cast<int>(a * mask);
                                scan[x] = qRgba((pr * na) / 255, (pg * na) / 255, (pb * na) / 255, na);
                            } else {
                                const QRgb mapped = lut[static_cast<size_t>(std::clamp(luma, 0, 255))];
                                const int nr = static_cast<int>(pr * (1.0f - mix) + qRed(mapped) * mix);
                                const int ng = static_cast<int>(pg * (1.0f - mix) + qGreen(mapped) * mix);
                                const int nb = static_cast<int>(pb * (1.0f - mix) + qBlue(mapped) * mix);
                                scan[x] = qRgba((nr * a) / 255, (ng * a) / 255, (nb * a) / 255, a);
                            }
                        }
                    }
                    painter.drawImage(0, 0, graded);
                }
            } else if (node.type == "switcher") {
                const QString mode = paramString(params, "mode", "bpm_cycle");
                const float opacity = clamp(evalParam("opacity", 1.0f), 0.0f, 1.0f);
                const char* kPorts[4] = {"in1", "in2", "in3", "in4"};
                std::vector<QImage> activeInputs;
                std::array<QImage, 4> allInputs;
                for (int k = 0; k < 4; ++k) {
                    allInputs[static_cast<size_t>(k)] = inputImage(kPorts[k]);
                    const auto nodeIt = compiled.inputs.find(index);
                    if (nodeIt != compiled.inputs.end() &&
                        nodeIt->second.find(kPorts[k]) != nodeIt->second.end()) {
                        activeInputs.push_back(allInputs[static_cast<size_t>(k)]);
                    }
                }
                if (activeInputs.empty()) activeInputs.push_back(allInputs[0]);

                painter.setOpacity(opacity);
                if (mode == QStringLiteral("stack_4_add") ||
                    mode == QStringLiteral("stack_4_screen")) {
                    if (mode == QStringLiteral("stack_4_add"))
                        painter.setCompositionMode(QPainter::CompositionMode_Plus);
                    else
                        painter.setCompositionMode(QPainter::CompositionMode_Screen);
                    for (int k = 0; k < 4; ++k) {
                        if (!allInputs[static_cast<size_t>(k)].isNull())
                            painter.drawImage(0, 0, allInputs[static_cast<size_t>(k)]);
                    }
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                } else if (mode == QStringLiteral("quad_split")) {
                    const int hw = width / 2;
                    const int hh = height / 2;
                    const QRect targets[4] = {QRect(0, 0, hw, hh), QRect(hw, 0, width - hw, hh),
                                              QRect(0, hh, hw, height - hh),
                                              QRect(hw, hh, width - hw, height - hh)};
                    for (int k = 0; k < 4; ++k) {
                        if (!allInputs[static_cast<size_t>(k)].isNull())
                            painter.drawImage(targets[k], allInputs[static_cast<size_t>(k)]);
                    }
                } else if (mode == QStringLiteral("manual_select")) {
                    const int sel = std::clamp(
                        static_cast<int>(std::lround(evalParam("select", 1.0f))) - 1, 0, 3);
                    if (!allInputs[static_cast<size_t>(sel)].isNull())
                        painter.drawImage(0, 0, allInputs[static_cast<size_t>(sel)]);
                } else {
                    // BPM Auto-Cycle with optional crossfade transition
                    const int count = static_cast<int>(activeInputs.size());
                    const double div = std::max(0.25, static_cast<double>(evalParam("division", 2.0f)));
                    const double cyclePos = std::max(0.0, beat) / div;
                    const int curIdx = static_cast<int>(std::floor(cyclePos)) % count;
                    const int nextIdx = (curIdx + 1) % count;
                    const double frac = cyclePos - std::floor(cyclePos);
                    const double trans = clamp(evalParam("transition", 0.35f), 0.0f, 0.95f);

                    if (!activeInputs[static_cast<size_t>(curIdx)].isNull()) {
                        painter.drawImage(0, 0, activeInputs[static_cast<size_t>(curIdx)]);
                    }
                    if (count > 1 && trans > 0.01 && frac > (1.0 - trans)) {
                        const double fade = (frac - (1.0 - trans)) / trans;
                        painter.setOpacity(opacity * fade);
                        if (!activeInputs[static_cast<size_t>(nextIdx)].isNull()) {
                            painter.drawImage(0, 0, activeInputs[static_cast<size_t>(nextIdx)]);
                        }
                    }
                }
                painter.setOpacity(1.0);
            }
            painter.end();
        }

        images[node.id] = output;
        lastVisual = output;
        // RONA_NODES_DEBUG prints nodes that dominate a frame; a full-frame QImage plus
        // QPainter costs are the usual suspects on integrated GPUs.
        static const bool logTiming = std::getenv("RONA_NODES_DEBUG") != nullptr;
        if (logTiming) {
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - nodeStart)
                                  .count();
            if (ms >= 1.5) std::fprintf(stderr, "nodes: %s %.1f ms\n", node.type.c_str(), ms);
        }
    }
    const QImage chosen = foundOutput ? result : lastVisual;
    return chosen.isNull() ? lazyEmpty() : chosen;
}

// --- audio graph ----------------------------------------------------------

struct AudioNodeState {
    double phase = 0.0;
    float filter = 0.0f;
    float filterRight = 0.0f;
    float envelope = 0.0f;
    double envelopeTime = 0.0;
    int lastTrigger = -1;
    uint32_t rng = 0x12345678u;
    int midiPitch = -1;
    double midiPhase = 0.0;
    float midiEnv = 0.0f;
    float midiVelocity = 0.8f;
    bool clockStarted = false;
    core::MidiSequencerEngine sequencer;
    core::DrumSequencerEngine drumSequencer;
    core::EuclideanSequencerEngine euclideanSequencer;
    core::M185SequencerEngine m185Sequencer;
    core::PolySynthEngine polySynth;
    core::DrumSynthEngine drumSynth;
    core::DrumPlayerEngine drumPlayer;
    core::KarplusStrongEngine karplusStrong;
    core::ModelDSynthEngine modelDSynth;
    core::LiveGranulatorEngine granulator;
    core::StutterEngine stutter;
    core::FreeverbEngine freeverb;
    core::MultitapDelayEngine multitapDelay;
    core::PumperEngine pumper;
    core::MetallicResonatorEngine metallic;
    core::WavetableSynthEngine wavetable;
    core::TransientShaperEngine transientShaper;
    core::AudioAnalyzeEngine audioAnalyze;
    core::BouncingBallsEngine bouncingBalls;
    core::ChorderEngine chorder;
    core::ArpeggiatorEngine arpeggiator;
    core::NoteEchoEngine noteEcho;
    std::array<core::SampleMidiEvent, 128> midiBlockEvents{};
    size_t midiBlockEventCount = 0;
    size_t midiEventCursor = 0;
    float seqModOut = 0.0f;
};

struct MidiPreviewNote {
    int pitch = 60;
    double start = 0.0;
    double length = 0.25;
    float velocity = 0.8f;
};


enum class WaveKind : uint8_t { Sine = 0, Saw = 1, Square = 2 };

WaveKind parseWaveKind(const core::json& params, const char* key) {
    const QString kind = paramString(params, key, "sine");
    if (kind == QStringLiteral("square")) return WaveKind::Square;
    if (kind == QStringLiteral("saw")) return WaveKind::Saw;
    return WaveKind::Sine;
}

float waveformKind(WaveKind kind, double phase) {
    const double wrapped = phase - std::floor(phase);
    if (kind == WaveKind::Square) return wrapped < 0.5 ? 1.0f : -1.0f;
    if (kind == WaveKind::Saw) return static_cast<float>(wrapped * 2.0 - 1.0);
    return static_cast<float>(std::sin(wrapped * 2.0 * 3.14159265358979));
}

enum class AudioOpKind : uint8_t {
    MidiClip,
    Sequencer,
    DrumSequencer,
    EuclideanSequencer,
    M185Sequencer,
    Synth,
    DrumSynth,
    DrumPlayer,
    KarplusStrong,
    ModelD,
    Granulator,
    Stutter,
    Reverb,
    MultitapDelay,
    Pumper,
    Metallic,
    Wavetable,
    TransientShaper,
    AudioAnalyze,
    Lfo,
    Envelope,
    Oscillator,
    AudioNoise,
    Filter,
    Gain,
    AudioOutput
};

struct PreparedAudioOp {
    size_t index = 0;
    AudioOpKind kind = AudioOpKind::Lfo;
    WaveKind wave = WaveKind::Sine;
    float p0 = 0.0f;
    float p1 = 0.0f;
    float p2 = 0.0f;
    float p3 = 0.0f;
    int inPort = -1;
    int modPortA = -1;
    int modPortB = -1;
    int modPortC = -1;
};

struct AudioBlock {
    float left = 0.0f;
    float right = 0.0f;
};

void renderAudioBlock(const CompiledGraph& compiled, std::vector<AudioNodeState>& states,
                      double startTime, double bpm, double rate, size_t sampleRate,
                      std::vector<float>& left, std::vector<float>& right) {
    const NodeGraph& graph = compiled.graph;
    if (states.size() != graph.nodes.size()) states.resize(graph.nodes.size());
    std::vector<float> values(graph.nodes.size(), 0.0f);
    std::vector<float> valuesRight(graph.nodes.size(), 0.0f);
    std::vector<std::vector<MidiPreviewNote>> midiNotes(graph.nodes.size());
    bool hasAudioOutput = false;
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const core::NodeGraphNode& node = graph.nodes[index];
        if (node.type == "audio_output") hasAudioOutput = true;
        if (node.type != "midi_clip" || !node.data.is_object()) continue;
        const auto it = node.data.find("notes");
        if (it == node.data.end() || !it->is_array()) continue;
        for (const core::json& item : *it) {
            if (!item.is_object()) continue;
            MidiPreviewNote note;
            note.pitch = item.value("pitch", 60);
            note.start = item.value("start", 0.0);
            note.length = item.value("length", 0.25);
            note.velocity = item.value("velocity", 0.8f);
            midiNotes[index].push_back(note);
        }
    }

    // MIDI destinations and clock outputs are handled once per block. Notes are scheduled
    // with a frame offset so the sink can deliver them at the right time instead of all at
    // the block boundary.
    if (bpm > 0.0 && rate > 0.0 && !left.empty()) {
        const double beatsPerSecond = bpm * rate / 60.0;
        const double startBeat = startTime * bpm / 60.0;
        const double endBeat =
            (startTime + static_cast<double>(left.size()) * rate /
                              static_cast<double>(sampleRate)) *
            bpm / 60.0;

        struct RoutedMidi {
            size_t destination = 0;
            size_t source = 0;
        };
        std::vector<RoutedMidi> routes;
        for (size_t index = 0; index < graph.nodes.size(); ++index) {
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "midi_out") continue;
            const auto inputs = compiled.inputs.find(index);
            if (inputs == compiled.inputs.end()) continue;
            const auto notes = inputs->second.find("notes");
            if (notes == inputs->second.end()) continue;
            routes.push_back(RoutedMidi{index, notes->second});
        }

        struct MidiEvent {
            double beat = 0.0;
            size_t destination = 0;
            uint8_t bytes[3] = {0, 0, 0};
            uint8_t length = 0;
        };
        std::vector<MidiEvent> events;

        // Evaluate all Multi-Mode Sequencer nodes at 960 PPQ across [startBeat, endBeat).
        constexpr uint32_t kPpq = 960u;
        const uint64_t startTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(startBeat * kPpq)));
        const uint64_t endTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(endBeat * kPpq)));
        for (size_t index = 0; index < graph.nodes.size(); ++index) {
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "sequencer") continue;
            AudioNodeState& state = states[index];
            core::SequencerConfig seqCfg = core::sequencerConfigFromJson(node.params);
            state.sequencer.configure(seqCfg);

            core::ClockContext clockCtx;
            clockCtx.bpm = bpm;
            clockCtx.ppq = kPpq;
            clockCtx.current_tick = startTick;
            clockCtx.step_index = static_cast<uint32_t>((startTick / (kPpq / 4u)));
            clockCtx.bar_phase = static_cast<float>(std::fmod(startBeat / 4.0, 1.0));
            clockCtx.is_playing = true;
            clockCtx.swing_amount = seqCfg.swing;

            std::array<core::ScheduledMidiEvent, 128> seqEvents{};
            core::ModulationPacket modPacket{};
            const size_t evCount = state.sequencer.evaluateTickRange(
                clockCtx, startTick, endTick, seqEvents.data(), seqEvents.size(), &modPacket);
            state.seqModOut = modPacket.value;
            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            const double tickSpan =
                static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

            for (size_t e = 0; e < evCount; ++e) {
                const core::ScheduledMidiEvent& sev = seqEvents[e];
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel = (sev.execute_tick > startTick)
                                           ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                                           : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))),
                        0, static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                } else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff &&
                           state.midiPitch == static_cast<int>(sev.data1)) {
                    state.midiPitch = -1;
                }
                for (const RoutedMidi& route : routes) {
                    if (route.source != index) continue;
                    MidiEvent outEv;
                    outEv.beat = static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.destination = route.destination;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    if (sev.type == core::ScheduledMidiEvent::Type::NoteOn)
                        outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff)
                        outEv.bytes[0] = static_cast<uint8_t>(0x80u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::ControlChange)
                        outEv.bytes[0] = static_cast<uint8_t>(0xB0u | ch);
                    else
                        continue;
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    events.push_back(outEv);
                }
            }
        }

        // Evaluate all Drum Sequencer (Syntetika-Studio StepSequencer) nodes at 960 PPQ.
        for (size_t index = 0; index < graph.nodes.size(); ++index) {
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "drum_sequencer") continue;
            AudioNodeState& state = states[index];
            core::DrumSequencerConfig dseqCfg =
                core::drumSequencerConfigFromJson(node.params, node.data);
            state.drumSequencer.configure(dseqCfg);

            std::vector<core::ScheduledMidiEvent> dseqEvents;
            int curStep = 0;
            float modOut = 0.0f;
            state.drumSequencer.evaluateTickRange(startTick, endTick, kPpq, dseqEvents, curStep,
                                                  modOut);
            state.seqModOut = modOut;
            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            const double tickSpan =
                static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

            for (const core::ScheduledMidiEvent& sev : dseqEvents) {
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel =
                        (sev.execute_tick > startTick)
                            ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                            : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))), 0,
                        static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                }
                for (const RoutedMidi& route : routes) {
                    if (route.source != index) continue;
                    MidiEvent outEv;
                    outEv.beat =
                        static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.destination = route.destination;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    events.push_back(outEv);
                }
            }
        }

        // Evaluate all Euclidean Sequencer and M185 Sequencer nodes at 960 PPQ.
        for (size_t index = 0; index < graph.nodes.size(); ++index) {
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "euclidean_sequencer" && node.type != "m185_sequencer") continue;
            AudioNodeState& state = states[index];
            std::vector<core::ScheduledMidiEvent> seqEvents;
            float modOut = 0.0f;

            if (node.type == "euclidean_sequencer") {
                core::EuclideanSequencerConfig eCfg =
                    core::euclideanSequencerConfigFromJson(node.params);
                state.euclideanSequencer.configure(eCfg);
                state.euclideanSequencer.evaluateTickRange(startTick, endTick, kPpq, seqEvents,
                                                           modOut);
            } else {
                core::M185SequencerConfig mCfg =
                    core::m185SequencerConfigFromJson(node.params, node.data);
                state.m185Sequencer.configure(mCfg);
                int stageIdx = 0;
                state.m185Sequencer.evaluateTickRange(startTick, endTick, kPpq, seqEvents, stageIdx,
                                                      modOut);
            }

            state.seqModOut = modOut;
            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            const double tickSpan =
                static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

            for (const core::ScheduledMidiEvent& sev : seqEvents) {
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel =
                        (sev.execute_tick > startTick)
                            ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                            : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))), 0,
                        static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                } else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff &&
                           state.midiPitch == static_cast<int>(sev.data1)) {
                    state.midiPitch = -1;
                }
                for (const RoutedMidi& route : routes) {
                    if (route.source != index) continue;
                    MidiEvent outEv;
                    outEv.beat =
                        static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.destination = route.destination;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    outEv.bytes[0] = static_cast<uint8_t>(
                        (sev.type == core::ScheduledMidiEvent::Type::NoteOn ? 0x90u : 0x80u) | ch);
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    events.push_back(outEv);
                }
            }
        }

        // Evaluate Bouncing Balls & topological MIDI FX chains (Chorder -> Arpeggiator -> NoteEcho)
        // in `compiled.order` so multi-stage MIDI -> MIDI -> Synth/MIDI-Out pipelines stay sample-accurate.
        for (size_t index : compiled.order) {
            if (index >= graph.nodes.size()) continue;
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "bouncing_balls" && node.type != "chorder" &&
                node.type != "arpeggiator" && node.type != "note_echo") {
                continue;
            }
            AudioNodeState& state = states[index];
            std::vector<core::ScheduledMidiEvent> outEvents;

            if (node.type == "bouncing_balls") {
                state.bouncingBalls.configure(core::bouncingBallsConfigFromJson(node.params));
                float modOut = 0.0f;
                state.bouncingBalls.evaluateTickRange(startTick, endTick, kPpq, outEvents, modOut);
                state.seqModOut = modOut;
            } else {
                std::vector<core::ScheduledMidiEvent> inEvents;
                const auto nodeIt = compiled.inputs.find(index);
                if (nodeIt != compiled.inputs.end()) {
                    const auto cit = nodeIt->second.find("in");
                    if (cit != nodeIt->second.end() && cit->second < states.size()) {
                        const AudioNodeState& srcState = states[cit->second];
                        inEvents.reserve(srcState.midiBlockEventCount);
                        for (size_t e = 0; e < srcState.midiBlockEventCount; ++e) {
                            inEvents.push_back(srcState.midiBlockEvents[e].event);
                        }
                    }
                }
                if (node.type == "chorder") {
                    state.chorder.configure(core::chorderConfigFromJson(node.params));
                    state.chorder.processBlock(startTick, endTick, inEvents, outEvents);
                } else if (node.type == "arpeggiator") {
                    state.arpeggiator.configure(core::arpeggiatorConfigFromJson(node.params));
                    float modOut = 0.0f;
                    state.arpeggiator.processBlock(startTick, endTick, kPpq, inEvents, outEvents,
                                                   modOut);
                    state.seqModOut = modOut;
                } else if (node.type == "note_echo") {
                    state.noteEcho.configure(core::noteEchoConfigFromJson(node.params));
                    state.noteEcho.processBlock(startTick, endTick, kPpq, inEvents, outEvents);
                }
            }

            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            const double tickSpan =
                static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

            for (const core::ScheduledMidiEvent& sev : outEvents) {
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel =
                        (sev.execute_tick > startTick)
                            ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                            : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))), 0,
                        static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                } else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff &&
                           state.midiPitch == static_cast<int>(sev.data1)) {
                    state.midiPitch = -1;
                }
                for (const RoutedMidi& route : routes) {
                    if (route.source != index) continue;
                    MidiEvent outEv;
                    outEv.beat =
                        static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.destination = route.destination;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    outEv.bytes[0] = static_cast<uint8_t>(
                        (sev.type == core::ScheduledMidiEvent::Type::NoteOn ? 0x90u : 0x80u) | ch);
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    events.push_back(outEv);
                }
            }
        }

        for (const RoutedMidi& route : routes) {
            const core::NodeGraphNode& destination = graph.nodes[route.destination];
            const std::string device =
                destination.data.is_object()
                    ? destination.data.value("device", std::string())
                    : std::string();
            if (device.empty()) continue;
            const size_t source = route.source;
            if (source >= graph.nodes.size() || graph.nodes[source].type != "midi_clip")
                continue;
            const double loop = std::clamp(
                static_cast<double>(
                    paramFloat(graph.nodes[source].params, "length_beats", 4.0f)),
                0.25, 64.0);
            const int channel =
                std::clamp(static_cast<int>(std::lround(
                               paramFloat(destination.params, "channel", 1.0f))),
                           1, 16) -
                1;

            const auto addEvent = [&](double beat, int pitch, int velocity, bool on) {
                if (beat < startBeat || beat >= endBeat) return;
                MidiEvent event;
                event.beat = beat;
                event.destination = route.destination;
                event.bytes[0] = static_cast<uint8_t>((on ? 0x90 : 0x80) | channel);
                event.bytes[1] = static_cast<uint8_t>(std::clamp(pitch, 0, 127));
                event.bytes[2] =
                    static_cast<uint8_t>(on ? std::clamp(velocity, 1, 127) : 0);
                event.length = 3;
                events.push_back(event);
            };

            const long long firstPass =
                static_cast<long long>(std::floor(startBeat / loop)) - 1;
            const long long lastPass =
                static_cast<long long>(std::floor(endBeat / loop)) + 1;
            for (long long pass = firstPass; pass <= lastPass; ++pass) {
                const double base = static_cast<double>(pass) * loop;
                for (const MidiPreviewNote& note : midiNotes[source]) {
                    if (note.start < 0.0 || note.start >= loop) continue;
                    const double onBeat = base + note.start;
                    const double offBeat = onBeat + std::max(0.01, note.length);
                    addEvent(onBeat, note.pitch,
                             static_cast<int>(std::lround(note.velocity * 127.0)), true);
                    addEvent(offBeat, note.pitch, 0, false);
                }
            }
        }

        std::sort(events.begin(), events.end(),
                  [](const MidiEvent& a, const MidiEvent& b) { return a.beat < b.beat; });
        for (const MidiEvent& event : events) {
            const core::NodeGraphNode& destination = graph.nodes[event.destination];
            const std::string device =
                destination.data.is_object()
                    ? destination.data.value("device", std::string())
                    : std::string();
            if (device.empty()) continue;
            const double delay =
                (event.beat - startBeat) / beatsPerSecond +
                static_cast<double>(paramFloat(destination.params, "offset_ms", 0.0f)) /
                    1000.0;
            MidiOutput::instance().send(device, event.bytes, event.length,
                                        std::max(0.0, delay));
        }

        std::set<std::string> clockDevices;
        for (size_t index = 0; index < graph.nodes.size(); ++index) {
            const core::NodeGraphNode& node = graph.nodes[index];
            if (node.type != "midi_clock_out") continue;
            const std::string device =
                node.data.is_object() ? node.data.value("device", std::string())
                                      : std::string();
            if (device.empty() || !clockDevices.insert(device).second) continue;
            AudioNodeState& state = states[index];
            if (!state.clockStarted) {
                const uint8_t start = 0xFA;
                MidiOutput::instance().send(device, &start, 1, 0.0);
                state.clockStarted = true;
            }
            const long long firstPulse =
                static_cast<long long>(std::ceil(startBeat * 24.0));
            const long long lastPulse =
                static_cast<long long>(std::floor((endBeat - 1e-9) * 24.0));
            for (long long pulse = firstPulse; pulse <= lastPulse; ++pulse) {
                const double delay =
                    (static_cast<double>(pulse) / 24.0 - startBeat) / beatsPerSecond;
                const uint8_t tick = 0xF8;
                MidiOutput::instance().send(device, &tick, 1, std::max(0.0, delay));
            }
        }
    }

    if (!hasAudioOutput) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        return;
    }

    // Pre-resolve audio node types, parameters, and input port indices once per block so the
    // 48 kHz inner sample loop performs zero JSON lookups, QString allocations, or map searches.
    auto resolveInputIdx = [&](size_t index, const char* port) -> int {
        const auto nodeIt = compiled.inputs.find(index);
        if (nodeIt == compiled.inputs.end()) return -1;
        const auto cableIt = nodeIt->second.find(port);
        if (cableIt == nodeIt->second.end()) return -1;
        return static_cast<int>(cableIt->second);
    };

    auto isBlockSequencer = [&](int portIdx) -> bool {
        if (portIdx < 0 || static_cast<size_t>(portIdx) >= graph.nodes.size()) return false;
        const std::string& t = graph.nodes[static_cast<size_t>(portIdx)].type;
        return t == "sequencer" || t == "drum_sequencer" || t == "euclidean_sequencer" ||
               t == "m185_sequencer" || t == "bouncing_balls" || t == "chorder" ||
               t == "arpeggiator" || t == "note_echo";
    };

    std::vector<PreparedAudioOp> ops;
    ops.reserve(compiled.order.size());
    for (size_t index : compiled.order) {
        if (index >= graph.nodes.size()) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Audio) continue;
        const core::json& params = node.params;
        PreparedAudioOp op;
        op.index = index;
        if (node.type == "midi_clip") {
            op.kind = AudioOpKind::MidiClip;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = std::clamp(paramFloat(params, "length_beats", 4.0f), 0.25f, 64.0f);
            op.p1 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "sequencer") {
            op.kind = AudioOpKind::Sequencer;
            op.wave = (paramString(params, "mode", "drum") == QStringLiteral("bassline"))
                          ? WaveKind::Saw
                          : WaveKind::Sine;
            op.p0 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "drum_sequencer" || node.type == "bouncing_balls" ||
                   node.type == "chorder" || node.type == "arpeggiator" ||
                   node.type == "note_echo") {
            op.kind = AudioOpKind::DrumSequencer;
        } else if (node.type == "euclidean_sequencer") {
            op.kind = AudioOpKind::EuclideanSequencer;
        } else if (node.type == "m185_sequencer") {
            op.kind = AudioOpKind::M185Sequencer;
        } else if (node.type == "synth") {
            op.kind = AudioOpKind::Synth;
            states[index].polySynth.configure(core::polySynthConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "env_mod");
        } else if (node.type == "drum_synth") {
            op.kind = AudioOpKind::DrumSynth;
            states[index].drumSynth.configure(core::drumSynthConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pitch_mod");
            op.modPortB = resolveInputIdx(index, "decay_mod");
            op.modPortC = resolveInputIdx(index, "drive_mod");
        } else if (node.type == "drum_player") {
            op.kind = AudioOpKind::DrumPlayer;
            states[index].drumPlayer.configure(
                core::drumPlayerConfigFromJson(params, node.data));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "pan_mod");
            op.modPortC = resolveInputIdx(index, "start_mod");
        } else if (node.type == "karplus_strong") {
            op.kind = AudioOpKind::KarplusStrong;
            states[index].karplusStrong.configure(core::karplusStrongConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "audio_in");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
            op.modPortC = resolveInputIdx(index, "filter_mod");
        } else if (node.type == "model_d") {
            op.kind = AudioOpKind::ModelD;
            states[index].modelDSynth.configure(core::modelDSynthConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "drive");
        } else if (node.type == "granulator") {
            op.kind = AudioOpKind::Granulator;
            states[index].granulator.configure(core::liveGranulatorConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "length_mod");
            op.modPortC = resolveInputIdx(index, "pos_mod");
        } else if (node.type == "stutter") {
            op.kind = AudioOpKind::Stutter;
            states[index].stutter.configure(core::stutterConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "trigger");
            op.modPortB = resolveInputIdx(index, "speed_mod");
        } else if (node.type == "reverb") {
            op.kind = AudioOpKind::Reverb;
            states[index].freeverb.configure(core::freeverbConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "room_mod");
            op.modPortB = resolveInputIdx(index, "wet_mod");
        } else if (node.type == "multitap_delay") {
            op.kind = AudioOpKind::MultitapDelay;
            states[index].multitapDelay.configure(core::multitapDelayConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "time_mod");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
        } else if (node.type == "pumper") {
            op.kind = AudioOpKind::Pumper;
            states[index].pumper.configure(core::pumperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "amount_mod");
        } else if (node.type == "metallic") {
            op.kind = AudioOpKind::Metallic;
            states[index].metallic.configure(core::metallicResonatorConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "decay_mod");
            op.modPortB = resolveInputIdx(index, "hardness_mod");
            op.modPortC = resolveInputIdx(index, "inharm_mod");
        } else if (node.type == "wavetable") {
            op.kind = AudioOpKind::Wavetable;
            states[index].wavetable.configure(core::wavetableSynthConfigFromJson(params));
            states[index].midiEventCursor = 0;
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pos_mod");
            op.modPortB = resolveInputIdx(index, "warp_mod");
            op.modPortC = resolveInputIdx(index, "cutoff_mod");
        } else if (node.type == "transient_shaper") {
            op.kind = AudioOpKind::TransientShaper;
            states[index].transientShaper.configure(core::transientShaperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "attack_mod");
            op.modPortB = resolveInputIdx(index, "sustain_mod");
        } else if (node.type == "audio_analyze") {
            op.kind = AudioOpKind::AudioAnalyze;
            states[index].audioAnalyze.configure(core::audioAnalyzeConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
        } else if (node.type == "lfo") {
            op.kind = AudioOpKind::Lfo;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "rate", 0.5f);
            op.p1 = paramFloat(params, "depth", 1.0f);
        } else if (node.type == "envelope") {
            op.kind = AudioOpKind::Envelope;
            op.p0 = std::max(0.125f, paramFloat(params, "beats", 1.0f));
            op.p1 = std::max(0.001f, paramFloat(params, "attack", 0.01f));
            op.p2 = std::max(0.001f, paramFloat(params, "decay", 0.18f));
            op.p3 = clamp(paramFloat(params, "sustain", 0.65f), 0.0f, 1.0f);
        } else if (node.type == "oscillator") {
            op.kind = AudioOpKind::Oscillator;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "freq", 220.0f);
            op.p1 = paramFloat(params, "gain", 0.4f);
            op.modPortA = resolveInputIdx(index, "freq");
            op.modPortB = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_noise") {
            op.kind = AudioOpKind::AudioNoise;
            op.p0 = paramFloat(params, "gain", 0.15f);
        } else if (node.type == "filter") {
            op.kind = AudioOpKind::Filter;
            op.p0 = paramFloat(params, "cutoff", 1400.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "cutoff");
        } else if (node.type == "gain") {
            op.kind = AudioOpKind::Gain;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_output") {
            op.kind = AudioOpKind::AudioOutput;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.p1 = paramFloat(params, "pan", 0.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
            op.modPortB = resolveInputIdx(index, "pan");
        } else {
            continue;
        }
        ops.push_back(op);
    }

    double time = startTime;
    const float dt = 1.0f / static_cast<float>(sampleRate);
    const double invSampleRate = 1.0 / static_cast<double>(sampleRate);
    const float maxCutoff = static_cast<float>(sampleRate) * 0.45f;

    for (size_t i = 0; i < left.size(); ++i) {
        const float beat = static_cast<float>(time * bpm / 60.0);
        AudioBlock mix;

        for (const PreparedAudioOp& op : ops) {
            const size_t index = op.index;
            AudioNodeState& state = states[index];

            switch (op.kind) {
            case AudioOpKind::MidiClip: {
                const double lengthBeats = static_cast<double>(op.p0);
                const double localBeat =
                    beat - std::floor(beat / lengthBeats) * lengthBeats;
                int active = -1;
                int bestPitch = -1;
                for (size_t n = 0; n < midiNotes[index].size(); ++n) {
                    const MidiPreviewNote& note = midiNotes[index][n];
                    if (localBeat >= note.start && localBeat < note.start + note.length &&
                        note.pitch >= bestPitch) {
                        active = static_cast<int>(n);
                        bestPitch = note.pitch;
                    }
                }
                if (active >= 0) {
                    const MidiPreviewNote& note =
                        midiNotes[index][static_cast<size_t>(active)];
                    if (state.midiPitch != note.pitch) {
                        state.midiPitch = note.pitch;
                        state.midiPhase = 0.0;
                        state.midiEnv = 0.0f;
                    }
                    const double freq =
                        440.0 * std::pow(2.0, (note.pitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 80.0f);
                    values[index] =
                        waveformKind(op.wave, state.midiPhase) *
                        op.p1 * note.velocity * state.midiEnv;
                } else {
                    state.midiPitch = -1;
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 25.0f);
                    values[index] = 0.0f;
                }
                break;
            }
            case AudioOpKind::Sequencer: {
                if (state.midiPitch >= 0) {
                    const double freq =
                        440.0 * std::pow(2.0, (state.midiPitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 120.0f);
                    values[index] = waveformKind(op.wave, state.midiPhase) *
                                    op.p0 * state.midiVelocity * state.midiEnv;
                } else {
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 28.0f);
                    if (state.midiEnv > 0.001f) {
                        values[index] = waveformKind(op.wave, state.midiPhase) *
                                        op.p0 * state.midiVelocity * state.midiEnv;
                    } else {
                        values[index] = state.seqModOut;
                    }
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSequencer:
            case AudioOpKind::EuclideanSequencer:
            case AudioOpKind::M185Sequencer: {
                values[index] = state.seqModOut;
                valuesRight[index] = state.seqModOut;
                break;
            }
            case AudioOpKind::Synth: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.polySynth.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            state.polySynth.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.polySynth.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float envMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.polySynth.renderSample(
                    static_cast<float>(sampleRate), cutMod, resMod, envMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSynth: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.drumSynth.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.drumSynth.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float pitchMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float decayMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.drumSynth.renderSample(
                    static_cast<float>(sampleRate), pitchMod, decayMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumPlayer: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.drumPlayer.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.drumPlayer.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float panMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float startMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f;
                float outR = 0.0f;
                state.drumPlayer.renderStereoSample(static_cast<float>(sampleRate), outL, outR,
                                                    speedMod, panMod, startMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::KarplusStrong: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.karplusStrong.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            state.karplusStrong.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.karplusStrong.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float audioIn =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float filtMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.karplusStrong.renderSample(
                    static_cast<float>(sampleRate), audioIn, fbMod, filtMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::ModelD: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.modelDSynth.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            state.modelDSynth.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.modelDSynth.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.modelDSynth.renderSample(
                    static_cast<float>(sampleRate), cutMod, resMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Granulator: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float lenMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float posMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.granulator.processStereoSample(static_cast<float>(sampleRate), inL, inR, outL,
                                                     outR, speedMod, lenMod, posMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Stutter: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float trigMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float speedMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.stutter.processStereoSample(static_cast<float>(sampleRate), bpm, beat, inL,
                                                  inR, outL, outR, trigMod, speedMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Reverb: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float roomMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float wetMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.freeverb.processStereoSample(inL, inR, outL, outR, roomMod, wetMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::MultitapDelay: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float timeMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.multitapDelay.processStereoSample(static_cast<float>(sampleRate), bpm, inL,
                                                        inR, outL, outR, timeMod, fbMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Pumper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float amtMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.pumper.processStereoSample(beat, inL, inR, outL, outR, amtMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Metallic: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.metallic.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.metallic.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float decMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float hardMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float inhMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.metallic.renderSample(
                    static_cast<float>(sampleRate), decMod, hardMod, inhMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Wavetable: {
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            state.wavetable.triggerEvent(
                                srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            state.wavetable.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            state.wavetable.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float posMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float warpMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float cutMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = state.wavetable.renderSample(
                    static_cast<float>(sampleRate), posMod, warpMod, cutMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::TransientShaper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float attMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float susMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.transientShaper.processStereoSample(static_cast<float>(sampleRate), inL, inR,
                                                          outL, outR, attMod, susMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::AudioAnalyze: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                values[index] = state.audioAnalyze.processSample(
                    static_cast<float>(sampleRate), inL, inR);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Lfo: {
                state.phase += static_cast<double>(op.p0) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * op.p1;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Envelope: {
                const double interval = static_cast<double>(op.p0);
                const int trigger = static_cast<int>(std::floor(beat / interval));
                if (trigger != state.lastTrigger) {
                    state.lastTrigger = trigger;
                    state.envelopeTime = 0.0;
                }
                state.envelopeTime += dt;
                const float attack = op.p1;
                const float decay = op.p2;
                const float sustain = op.p3;
                const double t = state.envelopeTime;
                if (t < attack)
                    state.envelope = static_cast<float>(t / attack);
                else if (t < attack + decay) {
                    const float u = static_cast<float>((t - attack) / decay);
                    state.envelope = 1.0f + (sustain - 1.0f) * u;
                } else {
                    state.envelope = sustain;
                }
                values[index] = state.envelope;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Oscillator: {
                float freq = op.p0;
                const float freqMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                freq *= clamp(1.0f + freqMod, 0.05f, 8.0f);
                freq = clamp(freq, 10.0f, 12000.0f);
                float gain = op.p1;
                const float gainMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 1.0f;
                gain *= clamp(gainMod, 0.0f, 1.0f);
                state.phase += static_cast<double>(freq) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * gain;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::AudioNoise: {
                state.rng ^= state.rng << 13;
                state.rng ^= state.rng >> 17;
                state.rng ^= state.rng << 5;
                const float n = static_cast<float>(state.rng & 0xFFFF) / 32768.0f - 1.0f;
                values[index] = n * op.p0;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Filter: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                float cutoff = op.p0;
                const float cutMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                cutoff *= clamp(1.0f + cutMod, 0.05f, 8.0f);
                cutoff = clamp(cutoff, 20.0f, maxCutoff);
                const float alpha = 1.0f - std::exp(-2.0f * 3.14159265f * cutoff * dt);
                state.filter += (inputL - state.filter) * alpha;
                state.filterRight += (inputR - state.filterRight) * alpha;
                values[index] = state.filter;
                valuesRight[index] = state.filterRight;
                break;
            }
            case AudioOpKind::Gain: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                values[index] = inputL * gain;
                valuesRight[index] = inputR * gain;
                break;
            }
            case AudioOpKind::AudioOutput: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inputL;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float panMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                const float pan = clamp(op.p1 + panMod, -1.0f, 1.0f);
                const float valueL = inputL * gain;
                const float valueR = inputR * gain;
                mix.left += valueL * (pan > 0.0f ? 1.0f - pan : 1.0f);
                mix.right += valueR * (pan < 0.0f ? 1.0f + pan : 1.0f);
                break;
            }
            }
        }

        left[i] = std::clamp(mix.left, -1.0f, 1.0f);
        right[i] = std::clamp(mix.right, -1.0f, 1.0f);
        time += rate * invSampleRate;
    }
}

// --- OBS source -----------------------------------------------------------

struct NodeGraphSource {
    obs_source_t* source = nullptr;

    std::mutex graphMutex;
    std::shared_ptr<const CompiledGraph> compiled;
    std::string graphText;
    std::atomic<int> width{kDefaultWidth};
    std::atomic<int> height{kDefaultHeight};
    std::atomic<double> bpm{120.0};
    std::atomic<double> rate{1.0};
    std::atomic<bool> playing{true};

    std::atomic<double> videoTime{0.0};
    std::atomic<double> audioTime{0.0};
    std::atomic<bool> audioClockValid{false};
    std::atomic<int64_t> audioLastNs{0};
    std::atomic<bool> resetAudioStates{false};

    std::atomic<uint64_t> graphVersion{0};
    std::atomic<bool> staticVisual{false};
    std::atomic<bool> hasAudioOrMidi{false};
    std::atomic<bool> frameDirty{true};
    std::atomic<bool> textureDirty{true};
    std::atomic<float> clipPosXNorm{0.0f};
    std::atomic<float> clipPosYNorm{0.0f};
    std::atomic<float> clipScaleX{1.0f};
    std::atomic<float> clipScaleY{1.0f};
    std::atomic<float> clipRotationDeg{0.0f};
    uint64_t audioGraphVersion = 0;
    std::vector<AudioNodeState> audioStates;
    std::thread audioThread;
    std::atomic<bool> audioQuit{false};

    // Graphics side (video thread).
    QImage frame;
    QImage noiseTile;
    gs_texture_t* texture = nullptr;
    int textureWidth = 0;
    int textureHeight = 0;
    uint64_t frameWidth = 0;
    uint64_t frameHeight = 0;
    double visualTime = 0.0;

    std::atomic<int> loggedError{0};
};

void sendClockControl(NodeGraphSource* data, const uint8_t* bytes, size_t length) {
    if (!data) return;
    std::shared_ptr<const CompiledGraph> compiled;
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        compiled = data->compiled;
    }
    if (!compiled) return;
    std::vector<std::string> devices;
    for (const core::NodeGraphNode& node : compiled->graph.nodes) {
        if (node.type != "midi_clock_out" || !node.data.is_object()) continue;
        const std::string device = node.data.value("device", std::string());
        if (device.empty()) continue;
        if (std::find(devices.begin(), devices.end(), device) != devices.end()) continue;
        devices.push_back(device);
        MidiOutput::instance().send(device, bytes, length, 0.0);
    }
}

void audioThreadMain(NodeGraphSource* data);

void compileAndStore(NodeGraphSource* data, const std::string& text, bool force = false) {
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (!force && !text.empty() && text == data->graphText) return;
        data->graphText = text;
    }

    NodeGraph graph;
    if (!text.empty()) {
        const core::json parsed = core::json::parse(text, nullptr, false);
        if (parsed.is_discarded()) {
            if (data->loggedError.fetch_add(1) == 0)
                std::fprintf(stderr, "rona-nodes: invalid graph JSON\n");
            return;
        }
        std::string error;
        graph = NodeGraph::fromJson(parsed, &error);
    } else {
        graph = NodeGraph::createDefault();
    }

    auto compiled = std::make_shared<CompiledGraph>();
    std::string error;
    if (!core::compileNodeGraph(graph, *compiled, &error)) {
        if (data->loggedError.fetch_add(1) == 0)
            std::fprintf(stderr, "rona-nodes: %s\n", error.c_str());
        return;
    }

    bool hasAudioOrMidi = false;
    for (const core::NodeGraphNode& node : graph.nodes) {
        if (node.type == "audio_output" || node.type == "midi_out" ||
            node.type == "midi_clock_out") {
            hasAudioOrMidi = true;
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        data->compiled = std::move(compiled);
        data->graphVersion.fetch_add(1);
    }
    data->hasAudioOrMidi.store(hasAudioOrMidi);
    if (!hasAudioOrMidi) data->audioClockValid.store(false);
    data->staticVisual.store(core::nodeGraphIsStatic(graph));
    data->frameDirty.store(true);
    data->textureDirty.store(true);
    data->loggedError.store(0);
}

void applySettings(NodeGraphSource* data, obs_data_t* settings) {
    const char* graph = obs_data_get_string(settings, "graph");
    compileAndStore(data, graph ? graph : std::string());

    int width = static_cast<int>(obs_data_get_int(settings, "width"));
    int height = static_cast<int>(obs_data_get_int(settings, "height"));
    if (width <= 0) width = kDefaultWidth;
    if (height <= 0) height = kDefaultHeight;
    width = std::clamp(width, 16, kMaxDimension);
    height = std::clamp(height, 16, kMaxDimension);
    data->width.store(width);
    data->height.store(height);
    data->frameDirty.store(true);
    data->textureDirty.store(true);

    const int speed = static_cast<int>(obs_data_get_int(settings, "speed_percent"));
    data->rate.store(speed > 0 ? static_cast<double>(speed) / 100.0 : 1.0);
    const double bpm = obs_data_get_double(settings, "bpm");
    data->bpm.store(bpm > 1.0 ? bpm : 120.0);
}

void* nodeCreate(obs_data_t* settings, obs_source_t* source) {
    auto* data = new NodeGraphSource;
    data->source = source;
    data->noiseTile = makeNoiseTile(0x51ED270Bu);
    applySettings(data, settings);
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        if (!data->compiled) {
            // applySettings compiles when graph is present; a brand-new source without
            // settings gets the default graph.
            data->graphText.clear();
        }
    }
    if (!data->compiled) compileAndStore(data, std::string(), true);
    data->audioThread = std::thread(audioThreadMain, data);
    return data;
}

void nodeDestroy(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->audioQuit.store(true);
    if (data->audioThread.joinable()) data->audioThread.join();
    if (data->texture) gs_texture_destroy(data->texture);
    delete data;
}

void nodeUpdate(void* p, obs_data_t* settings) {
    if (!p || !settings) return;
    applySettings(static_cast<NodeGraphSource*>(p), settings);
}

uint32_t nodeWidth(void* p) {
    return p ? static_cast<uint32_t>(std::max(1, static_cast<NodeGraphSource*>(p)->width.load()))
             : kDefaultWidth;
}

uint32_t nodeHeight(void* p) {
    return p ? static_cast<uint32_t>(std::max(1, static_cast<NodeGraphSource*>(p)->height.load()))
             : kDefaultHeight;
}

void nodeTick(void* p, float seconds) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;

    const double rate = data->rate.load();
    if (!data->playing.load() || rate <= 0.0) return;

    const int64_t now = static_cast<int64_t>(os_gettime_ns());
    const int64_t lastAudio = data->audioLastNs.load();
    const bool audioRecent = data->audioClockValid.load() && lastAudio > 0 &&
                             now - lastAudio < 200000000ll;
    double time = data->videoTime.load();
    if (audioRecent) {
        time = data->audioTime.load();
        data->videoTime.store(time);
    } else {
        time += static_cast<double>(seconds) * rate;
        data->videoTime.store(time);
    }

    if (!data->staticVisual.load()) {
        data->frameDirty.store(true);
    }
}

void nodeRender(void* p, gs_effect_t*) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;

    const int targetW = data->width.load();
    const int targetH = data->height.load();
    const bool sizeChanged =
        data->frame.isNull() || data->frame.width() != targetW || data->frame.height() != targetH;

    if (data->frameDirty.exchange(false) || sizeChanged) {
        std::shared_ptr<const CompiledGraph> compiled;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            compiled = data->compiled;
        }
        if (compiled) {
            const double time = data->videoTime.load();
            const double beat = time * data->bpm.load() / 60.0;
            ClipVectorTransform clipXform;
            clipXform.posXNorm = data->clipPosXNorm.load();
            clipXform.posYNorm = data->clipPosYNorm.load();
            clipXform.scaleX = data->clipScaleX.load();
            clipXform.scaleY = data->clipScaleY.load();
            clipXform.rotationDeg = data->clipRotationDeg.load();
            data->frame = renderVisual(*compiled, time, beat, targetW, targetH, data->noiseTile,
                                       clipXform);
            data->visualTime = time;
            data->textureDirty.store(true);
        }
    }

    if (data->frame.isNull()) return;
    const int width = data->frame.width();
    const int height = data->frame.height();
    if (!data->texture || data->textureWidth != width || data->textureHeight != height) {
        if (data->texture) gs_texture_destroy(data->texture);
        data->texture = gs_texture_create(static_cast<uint32_t>(width),
                                          static_cast<uint32_t>(height), GS_BGRA, 1, nullptr,
                                          GS_DYNAMIC);
        data->textureWidth = width;
        data->textureHeight = height;
    }
    if (!data->texture) return;
    if (data->textureDirty.load()) {
        gs_texture_set_image(data->texture, data->frame.constBits(),
                             data->frame.bytesPerLine(), false);
        data->textureDirty.store(false);
    }

    gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    if (!effect) return;
    gs_eparam_t* image = gs_effect_get_param_by_name(effect, "image");
    gs_effect_set_texture(image, data->texture);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(data->texture, 0, static_cast<uint32_t>(width),
                       static_cast<uint32_t>(height));
}

void pushAudioBlock(NodeGraphSource* data, const float* left, const float* right,
                    uint64_t timestamp) {
    struct obs_source_audio audio{};
    audio.data[0] = reinterpret_cast<const uint8_t*>(left);
    audio.data[1] = reinterpret_cast<const uint8_t*>(right);
    audio.frames = AUDIO_OUTPUT_FRAMES;
    audio.samples_per_sec = 48000;
    audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
    audio.speakers = SPEAKERS_STEREO;
    audio.timestamp = timestamp;
    obs_source_output_audio(data->source, &audio);
}

/// Node audio is pushed as a normal OBS audio stream rather than through audio_render: this
/// is the path OBS monitoring (and therefore what the user hears) consumes. The thread
/// renders one block per 1024 frames and paces itself in real time.
void audioThreadMain(NodeGraphSource* data) {
    constexpr double kSampleRate = 48000.0;
    std::vector<float> left(AUDIO_OUTPUT_FRAMES, 0.0f);
    std::vector<float> right(AUDIO_OUTPUT_FRAMES, 0.0f);
    auto next = std::chrono::steady_clock::now();
    uint64_t timestamp = os_gettime_ns();

    while (!data->audioQuit.load()) {
        if (!data->hasAudioOrMidi.load()) {
            data->audioClockValid.store(false);
            timestamp += static_cast<uint64_t>(AUDIO_OUTPUT_FRAMES) * 1000000000ull /
                         static_cast<uint64_t>(kSampleRate);
            next += std::chrono::microseconds(static_cast<long long>(AUDIO_OUTPUT_FRAMES) *
                                              1000000ll / static_cast<long long>(kSampleRate));
            const auto now = std::chrono::steady_clock::now();
            if (next < now - std::chrono::milliseconds(200)) next = now;
            std::this_thread::sleep_until(next);
            continue;
        }
        std::shared_ptr<const CompiledGraph> compiled;
        {
            std::lock_guard<std::mutex> lock(data->graphMutex);
            compiled = data->compiled;
        }

        if (data->resetAudioStates.exchange(false)) {
            if (compiled) data->audioStates.assign(compiled->graph.nodes.size(), AudioNodeState{});
            else data->audioStates.clear();
            data->audioClockValid.store(false);
        }

        const bool playing = data->playing.load() && data->rate.load() > 0.0;
        bool produced = false;
        if (compiled) {
            const uint64_t version = data->graphVersion.load();
            if (version != data->audioGraphVersion) {
                data->audioGraphVersion = version;
                data->audioStates.resize(compiled->graph.nodes.size());
            }
            if (data->audioStates.size() != compiled->graph.nodes.size())
                data->audioStates.resize(compiled->graph.nodes.size());

            if (playing) {
                double time = data->audioTime.load();
                if (!data->audioClockValid.load()) time = data->videoTime.load();
                renderAudioBlock(*compiled, data->audioStates, time, data->bpm.load(),
                                 data->rate.load(), static_cast<size_t>(kSampleRate), left,
                                 right);
                data->audioTime.store(time + static_cast<double>(AUDIO_OUTPUT_FRAMES) *
                                                 data->rate.load() / kSampleRate);
                produced = true;
            }
        }

        if (!produced) {
            std::fill(left.begin(), left.end(), 0.0f);
            std::fill(right.begin(), right.end(), 0.0f);
        }

        if (std::getenv("RONA_NODES_AUDIO_LOG")) {
            static std::atomic<int> blocks{0};
            const int block = blocks.fetch_add(1);
            if (block % 48 == 0) {
                float peak = 0.0f;
                double sum = 0.0;
                int crossings = 0;
                float previous = 0.0f;
                for (float sample : left) {
                    peak = std::max(peak, std::fabs(sample));
                    sum += static_cast<double>(sample) * sample;
                    if ((previous < 0.0f && sample >= 0.0f) ||
                        (previous > 0.0f && sample <= 0.0f))
                        ++crossings;
                    previous = sample;
                }
                const double rms = std::sqrt(sum / static_cast<double>(left.size()));
                const double hz = static_cast<double>(crossings) * kSampleRate /
                                  (2.0 * static_cast<double>(left.size()));
                std::fprintf(stderr,
                             "rona-nodes audio block=%d peak=%.3f rms=%.3f hz~%.1f\n", block,
                             peak, rms, hz);
            }
        }

        pushAudioBlock(data, left.data(), right.data(), timestamp);
        if (produced) {
            data->audioClockValid.store(true);
            data->audioLastNs.store(static_cast<int64_t>(os_gettime_ns()));
        }

        timestamp += static_cast<uint64_t>(AUDIO_OUTPUT_FRAMES) * 1000000000ull /
                     static_cast<uint64_t>(kSampleRate);
        next += std::chrono::microseconds(static_cast<long long>(AUDIO_OUTPUT_FRAMES) *
                                          1000000ll / static_cast<long long>(kSampleRate));
        const auto now = std::chrono::steady_clock::now();
        if (next < now - std::chrono::milliseconds(200)) next = now;
        std::this_thread::sleep_until(next);
    }
}

void nodeRestart(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->videoTime.store(0.0);
    data->audioTime.store(0.0);
    data->audioClockValid.store(false);
    data->audioLastNs.store(0);
    data->resetAudioStates.store(true);
    data->playing.store(true);
}

void nodePlayPause(void* p, bool pause) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const bool wasPlaying = data->playing.exchange(!pause);
    if (pause && wasPlaying) {
        const uint8_t stop = 0xFC;
        sendClockControl(data, &stop, 1);
    } else if (!pause && !wasPlaying) {
        const uint8_t resume = 0xFB;
        sendClockControl(data, &resume, 1);
    }
}

void nodeStop(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const bool wasPlaying = data->playing.exchange(false);
    if (wasPlaying) {
        const uint8_t stop = 0xFC;
        sendClockControl(data, &stop, 1);
    }
    data->videoTime.store(0.0);
    data->audioTime.store(0.0);
    data->audioClockValid.store(false);
    data->resetAudioStates.store(true);
}

int64_t nodeDuration(void*) { return 0; }

int64_t nodeTime(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return 0;
    return static_cast<int64_t>(std::llround(data->videoTime.load() * 1000.0));
}

void nodeSetTime(void* p, int64_t milliseconds) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    const double seconds = static_cast<double>(milliseconds) / 1000.0;
    data->videoTime.store(seconds);
    data->audioTime.store(seconds);
    data->audioClockValid.store(false);
    data->resetAudioStates.store(true);

    const double beats = seconds * data->bpm.load() / 60.0;
    const int sixteenths =
        std::clamp(static_cast<int>(std::lround(beats * 4.0)), 0, 16383);
    const uint8_t spp[3] = {0xF2, static_cast<uint8_t>(sixteenths & 0x7F),
                            static_cast<uint8_t>((sixteenths >> 7) & 0x7F)};
    sendClockControl(data, spp, 3);
}

const char* nodeName(void*) { return "Rona Nodes"; }

const obs_source_info kNodeGraphInfo = [] {
    obs_source_info info{};
    info.id = "rona_nodes";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
                        OBS_SOURCE_CONTROLLABLE_MEDIA;
    info.get_name = nodeName;
    info.create = nodeCreate;
    info.destroy = nodeDestroy;
    info.update = nodeUpdate;
    info.get_width = nodeWidth;
    info.get_height = nodeHeight;
    info.video_tick = nodeTick;
    info.video_render = nodeRender;
    info.media_restart = nodeRestart;
    info.media_play_pause = nodePlayPause;
    info.media_stop = nodeStop;
    info.media_get_duration = nodeDuration;
    info.media_get_time = nodeTime;
    info.media_set_time = nodeSetTime;
    return info;
}();

} // namespace

void registerNodeGraphSource() { obs_register_source(&kNodeGraphInfo); }

void setNodeGraphClipTransform(void* source, float posXNorm, float posYNorm, float scaleX,
                               float scaleY, float rotationDeg) {
    if (!source) return;
    auto* obsSource = static_cast<obs_source_t*>(source);
    const char* id = obs_source_get_id(obsSource);
    if (!id || std::strcmp(id, "rona_nodes") != 0) return;
    auto* data = static_cast<NodeGraphSource*>(obs_obj_get_data(obsSource));
    if (!data) return;

    constexpr float kEps = 1e-4f;
    bool changed = false;
    if (std::fabs(data->clipPosXNorm.load() - posXNorm) > kEps) {
        data->clipPosXNorm.store(posXNorm);
        changed = true;
    }
    if (std::fabs(data->clipPosYNorm.load() - posYNorm) > kEps) {
        data->clipPosYNorm.store(posYNorm);
        changed = true;
    }
    if (std::fabs(data->clipScaleX.load() - scaleX) > kEps) {
        data->clipScaleX.store(scaleX);
        changed = true;
    }
    if (std::fabs(data->clipScaleY.load() - scaleY) > kEps) {
        data->clipScaleY.store(scaleY);
        changed = true;
    }
    if (std::fabs(data->clipRotationDeg.load() - rotationDeg) > kEps) {
        data->clipRotationDeg.store(rotationDeg);
        changed = true;
    }
    if (changed) {
        data->frameDirty.store(true);
    }
}

} // namespace rona::render
#else
namespace rona::render {
void registerNodeGraphSource() {}
void setNodeGraphClipTransform(void*, float, float, float, float, float) {}
} // namespace rona::render
#endif
