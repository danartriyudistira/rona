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
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include "core/node_graph.h"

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

QImage renderVisual(const CompiledGraph& compiled, double time, double beat, int width,
                    int height, const QImage& noiseTile) {
    QImage empty(width, height, QImage::Format_ARGB32_Premultiplied);
    empty.fill(Qt::transparent);
    if (width <= 0 || height <= 0) return empty;

    std::unordered_map<uint32_t, QImage> images;
    const NodeGraph& graph = compiled.graph;
    QImage result = empty;
    QImage lastVisual = empty;
    bool foundOutput = false;

    for (size_t index : compiled.order) {
        if (index >= graph.nodes.size()) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Visual) continue;

        auto inputImage = [&](const char* port) -> QImage {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return empty;
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end()) return empty;
            const auto imageIt = images.find(graph.nodes[cableIt->second].id);
            return imageIt == images.end() ? empty : imageIt->second;
        };

        QImage output(width, height, QImage::Format_ARGB32_Premultiplied);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const core::json& params = node.params;

        if (node.type == "solid") {
            painter.fillRect(output.rect(), paramColor(params, "color", "#80FFD2"));
        } else if (node.type == "gradient") {
            const double angle = paramFloat(params, "angle", 0.0f) * 3.14159265358979 / 180.0;
            const double dx = std::cos(angle) * width * 0.5;
            const double dy = std::sin(angle) * height * 0.5;
            QLinearGradient gradient(width * 0.5 - dx, height * 0.5 - dy,
                                     width * 0.5 + dx, height * 0.5 + dy);
            gradient.setColorAt(0.0, paramColor(params, "color_a", "#101314"));
            gradient.setColorAt(1.0, paramColor(params, "color_b", "#80FFD2"));
            painter.fillRect(output.rect(), gradient);
        } else if (node.type == "noise") {
            const float scale = clamp(paramFloat(params, "scale", 1.0f), 0.05f, 8.0f);
            const float speed = paramFloat(params, "speed", 0.2f);
            const int tileSize = std::max(8, static_cast<int>(256.0f * scale));
            const double offset = std::fmod(time * speed * 60.0, static_cast<double>(tileSize));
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
            const float size = clamp(paramFloat(params, "size", 0.5f), 0.01f, 1.0f);
            const int extent = static_cast<int>(std::min(width, height) * size);
            const QRect rect((width - extent) / 2, (height - extent) / 2, extent, extent);
            painter.setPen(Qt::NoPen);
            painter.setBrush(paramColor(params, "color", "#80FFD2"));
            if (paramString(params, "shape", "circle") == QStringLiteral("rect"))
                painter.drawRect(rect);
            else
                painter.drawEllipse(rect);
        } else if (node.type == "transform") {
            const QImage input = inputImage("in");
            if (!input.isNull()) {
                const double posX = paramFloat(params, "pos_x", 0.0f) * width / 100.0;
                const double posY = paramFloat(params, "pos_y", 0.0f) * height / 100.0;
                const double scale = clamp(paramFloat(params, "scale", 100.0f), 0.0f, 400.0f) /
                                     100.0;
                const double rotation = paramFloat(params, "rotation", 0.0f);
                painter.translate(width * 0.5 + posX, height * 0.5 + posY);
                painter.rotate(rotation);
                painter.scale(scale, scale);
                painter.drawImage(-width * 0.5, -height * 0.5, input);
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
                painter.setOpacity(clamp(paramFloat(params, "opacity", 1.0f), 0.0f, 1.0f));
                painter.drawImage(0, 0, b);
            }
        } else if (node.type == "output") {
            painter.end();
            const QImage input = inputImage("in");
            result = input.isNull() ? empty : input;
            images[node.id] = result;
            foundOutput = true;
            continue;
        }

        painter.end();
        images[node.id] = output;
        lastVisual = output;
    }
    return foundOutput ? result : lastVisual;
}

// --- audio graph ----------------------------------------------------------

struct AudioNodeState {
    double phase = 0.0;
    float filter = 0.0f;
    float envelope = 0.0f;
    double envelopeTime = 0.0;
    int lastTrigger = -1;
    uint32_t rng = 0x12345678u;
    int midiPitch = -1;
    double midiPhase = 0.0;
    float midiEnv = 0.0f;
};

struct MidiPreviewNote {
    int pitch = 60;
    double start = 0.0;
    double length = 0.25;
    float velocity = 0.8f;
};

float waveform(const QString& kind, double phase) {
    const double wrapped = phase - std::floor(phase);
    if (kind == QStringLiteral("square")) return wrapped < 0.5 ? 1.0f : -1.0f;
    if (kind == QStringLiteral("saw")) return static_cast<float>(wrapped * 2.0 - 1.0);
    return static_cast<float>(std::sin(wrapped * 2.0 * 3.14159265358979));
}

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
    std::vector<std::vector<MidiPreviewNote>> midiNotes(graph.nodes.size());
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const core::NodeGraphNode& node = graph.nodes[index];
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
    double time = startTime;

    for (size_t i = 0; i < left.size(); ++i) {
        const float beat = static_cast<float>(time * bpm / 60.0);
        values.assign(graph.nodes.size(), 0.0f);
        AudioBlock mix;

        auto inputValue = [&](size_t index, const char* port, float fallback) {
            const auto nodeIt = compiled.inputs.find(index);
            if (nodeIt == compiled.inputs.end()) return fallback;
            const auto cableIt = nodeIt->second.find(port);
            if (cableIt == nodeIt->second.end()) return fallback;
            return values[cableIt->second];
        };

        for (size_t index : compiled.order) {
            if (index >= graph.nodes.size()) continue;
            const core::NodeGraphNode& node = graph.nodes[index];
            const NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec || spec->domain != core::NodeDomain::Audio) continue;
            AudioNodeState& state = states[index];
            const core::json& params = node.params;
            const float dt = 1.0f / static_cast<float>(sampleRate);

            if (node.type == "midi_clip") {
                const double lengthBeats =
                    std::clamp(static_cast<double>(paramFloat(params, "length_beats", 4.0f)),
                               0.25, 64.0);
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
                    state.midiPhase += freq / static_cast<double>(sampleRate);
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 80.0f);
                    const float gain = paramFloat(params, "gain", 0.35f);
                    values[index] =
                        waveform(paramString(params, "wave", "sine"), state.midiPhase) *
                        gain * note.velocity * state.midiEnv;
                } else {
                    state.midiPitch = -1;
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 25.0f);
                    values[index] = 0.0f;
                }
            } else if (node.type == "lfo") {
                const double rateHz = paramFloat(params, "rate", 0.5f);
                state.phase += rateHz / sampleRate;
                state.phase -= std::floor(state.phase);
                const float depth = paramFloat(params, "depth", 1.0f);
                values[index] = waveform(paramString(params, "wave", "sine"), state.phase) * depth;
            } else if (node.type == "envelope") {
                const double interval = std::max(0.125f, paramFloat(params, "beats", 1.0f));
                const int trigger = static_cast<int>(std::floor(beat / interval));
                if (trigger != state.lastTrigger) {
                    state.lastTrigger = trigger;
                    state.envelopeTime = 0.0;
                }
                state.envelopeTime += dt;
                const float attack = std::max(0.001f, paramFloat(params, "attack", 0.01f));
                const float decay = std::max(0.001f, paramFloat(params, "decay", 0.18f));
                const float sustain = clamp(paramFloat(params, "sustain", 0.65f), 0.0f, 1.0f);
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
            } else if (node.type == "oscillator") {
                const QString wave = paramString(params, "wave", "sine");
                float freq = paramFloat(params, "freq", 220.0f);
                freq *= clamp(1.0f + inputValue(index, "freq", 0.0f), 0.05f, 8.0f);
                freq = clamp(freq, 10.0f, 12000.0f);
                float gain = paramFloat(params, "gain", 0.4f);
                gain *= clamp(inputValue(index, "gain", 1.0f), 0.0f, 1.0f);
                state.phase += static_cast<double>(freq) / sampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveform(wave, state.phase) * gain;
            } else if (node.type == "noise") {
                state.rng ^= state.rng << 13;
                state.rng ^= state.rng >> 17;
                state.rng ^= state.rng << 5;
                const float n = static_cast<float>(state.rng & 0xFFFF) / 32768.0f - 1.0f;
                values[index] = n * paramFloat(params, "gain", 0.15f);
            } else if (node.type == "filter") {
                const float input = inputValue(index, "in", 0.0f);
                float cutoff = paramFloat(params, "cutoff", 1400.0f);
                cutoff *= clamp(1.0f + inputValue(index, "cutoff", 0.0f), 0.05f, 8.0f);
                cutoff = clamp(cutoff, 20.0f, static_cast<float>(sampleRate) * 0.45f);
                const float alpha = 1.0f - std::exp(-2.0f * 3.14159265f * cutoff /
                                                    static_cast<float>(sampleRate));
                state.filter += (input - state.filter) * alpha;
                values[index] = state.filter;
            } else if (node.type == "gain") {
                const float input = inputValue(index, "in", 0.0f);
                const float gain = paramFloat(params, "gain", 1.0f) *
                                   clamp(inputValue(index, "gain", 1.0f), 0.0f, 1.0f);
                values[index] = input * gain;
            } else if (node.type == "audio_output") {
                const float input = inputValue(index, "in", 0.0f);
                const float gain = paramFloat(params, "gain", 1.0f) *
                                   clamp(inputValue(index, "gain", 1.0f), 0.0f, 1.0f);
                const float pan = clamp(paramFloat(params, "pan", 0.0f) +
                                            inputValue(index, "pan", 0.0f),
                                        -1.0f, 1.0f);
                const float value = input * gain;
                mix.left += value * (pan > 0.0f ? 1.0f - pan : 1.0f);
                mix.right += value * (pan < 0.0f ? 1.0f + pan : 1.0f);
            }
        }

        left[i] = std::clamp(mix.left, -1.0f, 1.0f);
        right[i] = std::clamp(mix.right, -1.0f, 1.0f);
        time += rate / static_cast<double>(sampleRate);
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

    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        data->compiled = std::move(compiled);
        data->graphVersion.fetch_add(1);
    }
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
    } else {
        time += static_cast<double>(seconds) * rate;
        data->videoTime.store(time);
    }

    std::shared_ptr<const CompiledGraph> compiled;
    {
        std::lock_guard<std::mutex> lock(data->graphMutex);
        compiled = data->compiled;
    }
    if (!compiled) return;

    const int width = data->width.load();
    const int height = data->height.load();
    const double beat = time * data->bpm.load() / 60.0;
    data->frame = renderVisual(*compiled, time, beat, width, height, data->noiseTile);
    data->visualTime = time;
}

void nodeRender(void* p, gs_effect_t*) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data || data->frame.isNull()) return;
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
    gs_texture_set_image(data->texture, data->frame.constBits(), data->frame.bytesPerLine(),
                         false);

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
                data->audioStates.assign(compiled->graph.nodes.size(), AudioNodeState{});
            }
            if (data->audioStates.size() != compiled->graph.nodes.size())
                data->audioStates.assign(compiled->graph.nodes.size(), AudioNodeState{});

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
    if (data) data->playing.store(!pause);
}

void nodeStop(void* p) {
    auto* data = static_cast<NodeGraphSource*>(p);
    if (!data) return;
    data->playing.store(false);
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

} // namespace rona::render
#endif
