#pragma once

#include <cstdint>
#include <algorithm>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <vector>

#include "rona/domain/gain.h"
#include "rona/domain/model.h"
#include "extensions/source/source_size.h"

namespace rona::render {

/// Sentinel for LayerRuntime::active_deck meaning "the composition's current deck"
/// (used by legacy/default-initialised runtimes that select a clip from comp.layers).
inline constexpr size_t kNoActiveDeck = static_cast<size_t>(-1);

/// Per-layer runtime state. Owned by the UI; the renderer only reads a copy.
struct LayerRuntime {
    std::optional<size_t> active; ///< active column, nullopt when the layer is empty
    uint64_t clip_id = 0;         ///< id of the active clip (0 = none)
    /// Non-zero while a Timeline placement drives this layer. The clip body is resolved from
    /// `Composition::clips` by `clip_id` (placements may reference any pool clip, including
    /// one from another deck); Session launch resets this to 0.
    uint64_t placement_id = 0;
    /// Clip-local start tick for the active Timeline placement (placement.offsetTick plus
    /// local offset at seek/start). 0 for Session playback. Media playheads start from the
    /// corresponding beat-derived seconds.
    int64_t placement_clip_start_tick = 0;
    /// Incremented on Timeline `Seeked`/scrub jumps while the same placement stays active.
    /// Consumers seek the existing media/voice/graph in place without restarting the clip.
    int64_t placement_seek_serial = 0;
    /// Placement.loop: loop/loop-extend the clip for the full placement length while the
    /// Timeline owns this layer (even if the source clip's own play mode is not Loop).
    bool placement_loop = false;
    /// Instance playback key (G3.3): clip-derived for Session, placementId-based for Timeline.
    uint64_t instance_key = 0;
    uint64_t generation = 0;      ///< bumped on every trigger, so a retrigger restarts
    /// Deck that owns `active`. Switching the visible deck does not stop playback: a layer
    /// keeps playing its active clip from this deck until a clip is triggered in the selected
    /// deck. kNoActiveDeck means the current composition deck.
    size_t active_deck = kNoActiveDeck;
    std::optional<size_t> queued; ///< column waiting for a quantise boundary
    bool queuedClear = false;     ///< empty column slot: clear this layer at the boundary
    double queued_beat = 0.0;     ///< beat at which the queued launch fires
    double active_since = 0.0;    ///< time the active clip started (envelope trigger)
    double active_since_beat = 0.0; ///< master beat when the active clip started (autopilot Beats)
    /// Clip id whose playback is being carried to this layer by a cross-layer move. The
    /// renderer consumes it once: it must attach without restarting the media.
    uint64_t carry_id = 0;
};

/// True when the layer runtime's active clip is the given column of the current deck.
inline bool runtimeActiveInDeck(const LayerRuntime& rt, size_t currentDeck, size_t column) {
    return rt.active && *rt.active == column &&
           (rt.active_deck == kNoActiveDeck || rt.active_deck == currentDeck);
}

/// True when the layer runtime's active clip belongs to the current deck (not a deck the
/// user switched away from). Timeline placements belong to the composition, not a deck.
inline bool runtimeActiveInCurrentDeck(const LayerRuntime& rt, size_t currentDeck) {
    if (rt.placement_id != 0) return true;
    return rt.active && (rt.active_deck == kNoActiveDeck || rt.active_deck == currentDeck);
}

/// Resolves the clip that is actually playing on `layerIndex`, following `active_deck` when
/// the user has switched to another deck and the old deck's clip must keep playing. Timeline
/// placements resolve through the composition clip pool so any clip can be placed on any
/// layer regardless of the visible deck.
inline const core::Clip* activeClipFor(const core::Composition& comp, const LayerRuntime& rt,
                                       size_t layerIndex) {
    if (rt.placement_id != 0) {
        if (rt.clip_id != 0) {
            const auto it = comp.clips.find(rt.clip_id);
            if (it != comp.clips.end()) return &it->second;
        }
        return nullptr;
    }
    if (!rt.active) return nullptr;
    const size_t column = *rt.active;
    const bool fromCurrentDeck =
        rt.active_deck == kNoActiveDeck || rt.active_deck == comp.current_deck;
    if (fromCurrentDeck && layerIndex < comp.layers.size() &&
        column < comp.layers[layerIndex].clips.size()) {
        const auto& slot = comp.layers[layerIndex].clips[column];
        if (slot) return &*slot;
    }
    if (rt.active_deck != kNoActiveDeck && rt.active_deck < comp.decks.size()) {
        const core::Deck& deck = comp.decks[rt.active_deck];
        if (layerIndex < deck.clips.size() && column < deck.clips[layerIndex].size()) {
            const auto& slot = deck.clips[layerIndex][column];
            if (slot) return &*slot;
        }
    }
    return nullptr;
}

enum class MixEventKind { Ended, Error };

struct MixEvent {
    MixEventKind kind = MixEventKind::Ended;
    size_t layer = 0;
    uint64_t clip_id = 0;
};

/// A captured clip thumbnail, sent from the renderer to the UI.
struct ThumbEvent {
    uint64_t clip_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

/// Live settings update for an OBS source, sent from the UI to the renderer.
struct SourceUpdate {
    uint64_t clip_id = 0;
    std::string id;
    core::json settings;
    uint64_t seq = 0; ///< monotonic id so output and preview can both consume it
};

/// The clip cued in the preview monitor. Never affects the composition output.
struct PreviewState {
    std::optional<core::Clip> clip;
    uint64_t generation = 0;
};

/// A control command for the preview transport, sent from the UI to the renderer.
struct PreviewCommand {
    enum Kind { PlayPause, Restart, Seek } kind = PlayPause;
    bool paused = false;
    double seconds = 0.0;
};

/// Live transform editing in the preview monitor: which clip shows a gizmo and which handle
/// is hovered or being dragged. Written by the UI, read by the renderer.
struct TransformEditState {
    uint64_t clip_id = 0; ///< 0 = no gizmo
    int hover = 0;        ///< core::TransformHandle
    int drag = 0;         ///< core::TransformHandle
};

/// The program (live) state, captured by Take. An independent copy of the composition and
/// the layer runtime, so selecting clips or editing transforms in the preview does not leak
/// to the program until it is taken -- OBS studio mode behaviour.
struct ProgramSnapshot {
    core::Composition comp;
    std::vector<LayerRuntime> layers;
    uint64_t generation = 0;
    bool valid = false;
};

/// The state the composition source draws each frame. Owned by the UI; the renderer
/// takes an immutable view under `mutex`.
struct MixState {
    const core::Composition* comp = nullptr;
    std::vector<LayerRuntime> layers;
    PreviewState preview;
    double time = 0.0;
    float beat = 0.0f;
    /// Global transport pause (Layer Control play/pause/stop). Freezes every active clip,
    /// the BPM clock and the engines without editing the clips' own direction property.
    bool transportPaused = false;
    int activeColumn = -1;
    int queuedColumn = -1;
    double queuedColumnBeat = 0.0;
    /// Bumped when the whole project is replaced so renderers drop cached sources.
    uint64_t resetGeneration = 0;
    /// OBS-style monitors: in studio mode the edit preview owns the gizmo, in non-studio the
    /// program monitor does.
    bool studioMode = true;
    /// Gizmo state for the preview monitor's transform editing.
    TransformEditState transformEdit;
    /// What the audience sees in studio mode; updated only by Take.
    ProgramSnapshot program;

    /// Media events reported by the renderer, drained by the UI each tick.
    std::vector<MixEvent> events;
    /// Captured thumbnails for the grid, drained by the UI each tick.
    std::vector<ThumbEvent> thumbs;
    /// Clips whose thumbnail is already known (loaded from the project or captured once).
    /// The renderer never refreshes these on its own: a clip thumbnail is a still. The
    /// right-click menu asks for a new one explicitly.
    std::unordered_set<uint64_t> knownThumbs;
    /// Clip ids the UI asked to re-capture from the running source.
    std::vector<uint64_t> thumbRequests;
    /// Preview transport commands, drained by the renderer each frame.
    std::vector<PreviewCommand> previewCommands;
    /// Renderer readiness: generation of each layer/preview clip whose OBS source has
    /// finished opening/restarting. The UI waits for this before touching OBS source APIs
    /// from the UI thread, so switching clips never blocks the UI on decoder startup.
    std::vector<uint64_t> readyLayerGenerations;
    uint64_t readyProgramGeneration = 0;
    uint64_t readyPreviewGeneration = 0;
    /// Clip ids that left the output and must be muted; drained on the OBS video thread.
    std::vector<uint64_t> pendingSilenceClips;
    /// Live source settings updates, drained by the renderer each frame.
    std::vector<SourceUpdate> sourceUpdates;
    uint64_t sourceUpdateSeq = 0;
    /// Cooked clip playback: project cook cache directory and project folder used for
    /// verifying cook keys. Updated by MainWindow when the project path changes.
    std::string cookCacheDir;
    std::string cookProjectDir;

    // Preview transport state, reported by the renderer each frame.
    bool previewHasClip = false;
    bool previewPlaying = false;
    int64_t previewTimeMs = 0;
    int64_t previewDurationMs = 0;

    // Live 3-band FFT levels (Low / Mid / High, 0..1), updated by the UI/audio engine.
    std::array<float, 3> compositionFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> externalFft{0.0f, 0.0f, 0.0f};
    std::unordered_map<uint64_t, std::array<float, 3>> clipFft;
    /// Native OBS audio-capture probe bands, keyed by clip id. Kept separate from the
    /// UI-published `clipFft` map so engine FFT values can fall back to zero cleanly instead
    /// of being latched by max() against the previous frame. Guarded by its own mutex so the
    /// OBS audio callback never blocks on the UI render-state mutex.
    std::mutex nativeFftMutex;
    std::unordered_map<uint64_t, std::array<float, 3>> nativeClipFft;

    std::recursive_mutex mutex;
};

/// An immutable copy of what the renderer needs for one frame.
struct LayerView {
    size_t index = 0;
    float opacity = 1.0f;
    core::BlendMode blend = core::BlendMode::Normal;
    float transition_secs = 0.0f;
    /// How the incoming clip composites while the layer transition runs. nullopt = keep the
    /// layer/clip blend (a hard blend), so the fade is a pure opacity crossfade.
    std::optional<core::BlendMode> transition_blend;
    bool bypass = false;
    bool solo = false;
    std::optional<core::Clip> clip; ///< active clip, if any
    /// Layer-wide effects. They are applied on top of the active clip's own chain, so they
    /// persist across clip changes on this layer.
    std::vector<core::Effect> effects;
    uint64_t generation = 0;
    /// The clip is being carried from another layer: attach without restarting playback.
    bool carry = false;
    float crossfadeGain = 1.0f;
    /// Final gains from core::layerGain(). The renderer and the audio engine use these and
    /// never re-derive the fader/gate/crossfader math themselves.
    float video = 1.0f;
    float audio = 1.0f;
    float pan = 0.0f;
    std::array<float, 3> clip_fft{0.0f, 0.0f, 0.0f};
};

struct MixView {
    std::vector<LayerView> layers;
    float comp_master = 1.0f;
    double time = 0.0;
    float beat = 0.0f;
    bool transport_paused = false;
    bool any_solo = false;
    uint64_t reset_generation = 0;
    std::vector<core::Effect> comp_effects;
    std::array<float, 8> dashboard{};
    float crossfader_phase = 0.5f;
    std::array<float, 3> composition_fft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> external_fft{0.0f, 0.0f, 0.0f};
};

inline MixView takeView(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);

    MixView view;
    view.time = state.time;
    view.beat = state.beat;
    view.transport_paused = state.transportPaused;
    view.reset_generation = state.resetGeneration;
    view.composition_fft = state.compositionFft;
    view.external_fft = state.externalFft;
    if (!state.comp) return view;
    view.comp_master = state.comp->master;
    view.dashboard = state.comp->dashboard;
    view.crossfader_phase = state.comp->crossfader.position;
    view.comp_effects = state.comp->effects;

    const auto& layers = state.comp->layers;
    bool anySolo = false;
    for (const core::Layer& layer : layers) anySolo = anySolo || layer.solo;
    view.any_solo = anySolo;

    view.layers.reserve(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        const core::Layer& layer = layers[i];
        LayerView lv;
        lv.index = i;
        lv.opacity = layer.opacity;
        lv.blend = layer.blend;
        lv.transition_secs = layer.transition_secs;
        lv.transition_blend = layer.transition_blend;
        lv.bypass = layer.bypass;
        lv.solo = layer.solo;
        lv.effects = layer.effects;

        if (i < state.layers.size()) {
            LayerRuntime& rt = state.layers[i];
            lv.generation = rt.generation;
            if (const core::Clip* active = activeClipFor(*state.comp, rt, i)) {
                lv.clip = *active;
                // Sources render at the composition resolution so nothing is upscaled; the
                // project values are kept in sync by the UI, this is the render-time guard.
                core::applyCanvasSize(*lv.clip, static_cast<int>(state.comp->width),
                                      static_cast<int>(state.comp->height));
            }
            if (rt.carry_id != 0) {
                // A cross-layer move asked for this clip to keep playing: the first frame that
                // renders it attaches the source without a restart.
                lv.carry = lv.clip && lv.clip->id == rt.carry_id;
                rt.carry_id = 0;
            }
        }

        const core::Clip* clip = lv.clip ? &*lv.clip : nullptr;
        if (clip) {
            if (const auto fit = state.clipFft.find(clip->id); fit != state.clipFft.end())
                lv.clip_fft = fit->second;
        }
        const core::LayerGain gain = core::layerGain(
            layer, state.comp->crossfader, view.comp_master, clip, anySolo);
        lv.video = gain.video;
        lv.audio = gain.audio;
        lv.pan = gain.pan;
        lv.crossfadeGain = core::crossfadeSideGain(
            layer.crossfade, state.comp->crossfader.position, state.comp->crossfader.curve);
        view.layers.push_back(std::move(lv));
    }
    return view;
}

inline std::vector<MixEvent> takeEvents(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    std::vector<MixEvent> events;
    events.swap(state.events);
    return events;
}

/// The program is rendered from the snapshot, with the same layer view the preview uses.
/// Performance controls (master fader, crossfader) stay live; clip selection and clip
/// properties come from the snapshot.
struct ProgramView {
    bool valid = false;
    uint64_t generation = 0;
    float comp_master = 1.0f;
    double time = 0.0;
    float beat = 0.0f;
    bool transport_paused = false;
    bool any_solo = false;
    std::vector<core::Effect> comp_effects;
    std::array<float, 8> dashboard{};
    float crossfader_phase = 0.5f;
    std::array<float, 3> composition_fft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> external_fft{0.0f, 0.0f, 0.0f};
    std::vector<LayerView> layers;
};

inline ProgramView takeProgramView(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    ProgramView view;
    view.time = state.time;
    view.beat = state.beat;
    view.transport_paused = state.transportPaused;
    view.composition_fft = state.compositionFft;
    view.external_fft = state.externalFft;
    if (!state.program.valid) return view;

    view.valid = true;
    view.generation = state.program.generation;
    // Performance controls stay live in Studio: the composition master, crossfader and every
    // Layer Control fader/gate (V opacity, M master, A volume, bypass/solo, blend, crossfade
    // bus, transition, pan) come from the live composition. Only clip selection, clip
    // properties/transform and the program layer runtime come from the taken snapshot.
    const core::Composition* live = state.comp;
    const core::Crossfader& crossfader =
        live ? live->crossfader : state.program.comp.crossfader;
    view.comp_master = live ? live->master : state.program.comp.master;
    view.dashboard = state.program.comp.dashboard;
    view.crossfader_phase = crossfader.position;
    view.comp_effects = state.program.comp.effects;

    const auto& layers = state.program.comp.layers;
    bool anySolo = false;
    for (size_t i = 0; i < layers.size(); ++i) {
        if (live && i < live->layers.size()) {
            anySolo = anySolo || live->layers[i].solo;
        } else {
            anySolo = anySolo || layers[i].solo;
        }
    }
    view.any_solo = anySolo;

    view.layers.reserve(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        const core::Layer& layer = layers[i];
        const core::Layer& perf = (live && i < live->layers.size()) ? live->layers[i] : layer;
        LayerView lv;
        lv.index = i;
        lv.opacity = perf.opacity;
        lv.blend = perf.blend;
        lv.transition_secs = perf.transition_secs;
        lv.transition_blend = perf.transition_blend;
        lv.bypass = perf.bypass;
        lv.solo = perf.solo;
        lv.effects = layer.effects;
        lv.generation = state.program.generation;

        if (i < state.program.layers.size()) {
            const LayerRuntime& rt = state.program.layers[i];
            if (const core::Clip* active = activeClipFor(state.program.comp, rt, i)) {
                lv.clip = *active;
                // Sources render at the composition resolution so nothing is upscaled; the
                // project values are kept in sync by the UI, this is the render-time guard.
                core::applyCanvasSize(*lv.clip, static_cast<int>(state.program.comp.width),
                                      static_cast<int>(state.program.comp.height));
            }
        }

        const core::Clip* clip = lv.clip ? &*lv.clip : nullptr;
        if (clip) {
            if (const auto fit = state.clipFft.find(clip->id); fit != state.clipFft.end())
                lv.clip_fft = fit->second;
        }
        const core::LayerGain gain =
            core::layerGain(perf, crossfader, view.comp_master, clip, anySolo);
        lv.video = gain.video;
        lv.audio = gain.audio;
        lv.pan = gain.pan;
        lv.crossfadeGain = core::crossfadeSideGain(
            perf.crossfade, crossfader.position, crossfader.curve);
        view.layers.push_back(std::move(lv));
    }
    return view;
}

/// Copies the live edit state to the program. Queued launches are dropped: a take is a cut.
inline void takeProgram(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    if (!state.comp) return;
    state.program.comp = *state.comp;
    state.program.layers = state.layers;
    for (LayerRuntime& layer : state.program.layers) {
        layer.queued.reset();
        layer.queuedClear = false;
    }
    state.program.generation++;
    state.program.valid = true;
}

/// Drops the program snapshot (used when the project is replaced).
inline void clearProgram(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    state.program.valid = false;
    state.program.generation++;
    state.program.layers.clear();
}

struct PreviewView {
    std::optional<core::Clip> clip;
    uint64_t generation = 0;
    double time = 0.0;
    float beat = 0.0f;
    bool transport_paused = false;
    uint64_t reset_generation = 0;
    std::array<float, 8> dashboard{};
    float crossfader_phase = 0.5f;
    std::array<float, 3> composition_fft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> external_fft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> clip_fft{0.0f, 0.0f, 0.0f};
};

inline PreviewView takePreview(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    PreviewView view;
    view.clip = state.preview.clip;
    view.generation = state.preview.generation;
    view.time = state.time;
    view.beat = state.beat;
    view.transport_paused = state.transportPaused;
    view.reset_generation = state.resetGeneration;
    view.composition_fft = state.compositionFft;
    view.external_fft = state.externalFft;
    if (view.clip) {
        if (const auto fit = state.clipFft.find(view.clip->id); fit != state.clipFft.end())
            view.clip_fft = fit->second;
    }
    if (state.comp) {
        view.dashboard = state.comp->dashboard;
        view.crossfader_phase = state.comp->crossfader.position;
    }
    return view;
}

inline std::vector<ThumbEvent> takeThumbs(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    std::vector<ThumbEvent> thumbs;
    thumbs.swap(state.thumbs);
    return thumbs;
}

/// Marks that a clip already has a thumbnail, so the renderer leaves its still alone.
inline void markThumbnailKnown(MixState& state, uint64_t clipId) {
    if (clipId == 0) return;
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    state.knownThumbs.insert(clipId);
}

/// Asks the renderer to grab the clip's current frame once (Resolume's Update Thumbnail).
inline void requestThumbnail(MixState& state, uint64_t clipId) {
    if (clipId == 0) return;
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    state.knownThumbs.erase(clipId);
    state.thumbRequests.push_back(clipId);
}

inline std::vector<PreviewCommand> takePreviewCommands(MixState& state) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    std::vector<PreviewCommand> commands;
    commands.swap(state.previewCommands);
    return commands;
}

inline void sendPreviewCommand(MixState& state, PreviewCommand command) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    state.previewCommands.push_back(command);
}

/// Returns source updates newer than `seen` and advances it. Both the output and the
/// preview context consume updates independently, so one monitor cannot starve the other.
inline std::vector<SourceUpdate> takeSourceUpdates(MixState& state, uint64_t& seen) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    std::vector<SourceUpdate> updates;
    for (const SourceUpdate& update : state.sourceUpdates) {
        if (update.seq > seen) updates.push_back(update);
    }
    if (!state.sourceUpdates.empty()) seen = state.sourceUpdates.back().seq;
    return updates;
}

inline void sendSourceUpdate(MixState& state, SourceUpdate update) {
    std::lock_guard<std::recursive_mutex> lock(state.mutex);
    update.seq = ++state.sourceUpdateSeq;
    state.sourceUpdates.push_back(std::move(update));
    // Keep the backlog bounded. Updates carry full settings, so the newest one for a
    // clip always supersedes older ones even if a monitor has not consumed them yet.
    if (state.sourceUpdates.size() > 2048) {
        const size_t drop = state.sourceUpdates.size() - 1024;
        state.sourceUpdates.erase(state.sourceUpdates.begin(),
                                  state.sourceUpdates.begin() + drop);
    }
}

/// Sets the state the composition source renders. Pass nullptr to stop drawing it.
void setMixState(MixState* state);

} // namespace rona::render
