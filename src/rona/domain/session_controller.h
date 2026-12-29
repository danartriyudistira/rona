#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "rona/domain/types.h"

namespace rona::core {

/// Metadata for one Session grid cell, supplied by the host/controller owner.
struct SessionCellInfo {
    bool hasClip = false;
    uint64_t clipId = 0;
    /// Per-clip launch quantise override: 0 follow composition, 1 beat, 2 bar, 3 2 bars,
    /// 4 4 bars, 5 1/2 bar, 6 1/4 bar, 7 8 bars, -1 no quantise.
    int beatSnap = 0;
    bool ignoreColumn = false;
    TriggerStyle trigger = TriggerStyle::Normal;
    PlayMode playMode = PlayMode::Loop;
    PlayModeAway playModeAway = PlayModeAway::Restart;
    Autopilot autopilot = Autopilot::Off;
    AutopilotDuration autopilotDurationType = AutopilotDuration::OnEnd;
    double autopilotDuration = 0.0;
    AutopilotRandom autopilotRandom = AutopilotRandom::Any;
    bool autopilotLoop = false;
};

/// Per-layer configuration known to the headless controller.
struct SessionLayerConfig {
    /// 0 layer determined, 1 ignore column, 2 never ignore.
    int ignoreColumn = 0;
    std::vector<SessionCellInfo> cells;
};

/// Per-layer runtime state (mirrors the Session portion of LayerRuntime).
struct SessionLayerState {
    std::optional<int> activeColumn;
    uint64_t activeClipId = 0;
    uint64_t generation = 0;
    std::optional<int> queuedColumn;
    double queuedBeat = 0.0;
    bool queuedClear = false;
    /// True when the pending boundary came from a single-cell trigger (honours Toggle);
    /// false for column launches (always apply the column).
    bool queuedTrigger = false;
    bool error = false;
    /// Wall-clock and beat timestamps of the last activation (autopilot Beats/Seconds).
    double activeSinceSeconds = 0.0;
    double activeSinceBeat = 0.0;
    /// False when the active clip belongs to a deck that is not currently visible; the
    /// host uses this to leave that clip looping untouched instead of autopiloting.
    bool autopilotAllowed = true;
};

enum class SessionEventType {
    Launched,
    Queued,
    Stopped,
    ClearedLayer,
    Ended,
    Error
};

struct SessionEvent {
    SessionEventType type = SessionEventType::Launched;
    int layer = -1;
    int column = -1;
    uint64_t clipId = 0;
    double beat = 0.0;
    std::string detail;
    /// True when the event came from a column launch (UI preview does not follow columns).
    bool fromColumn = false;
};

/// Boundary command kinds mirrored from the transport scheduler (G2.4).
enum class SessionBoundaryKind { Launch, LaunchColumn, Stop, Clear, Seek };

enum class SessionCommandKind {
    LaunchColumn,
    TriggerCell,
    StopLayer,
    ClearLayer
};

struct ScheduledSessionCommand {
    double atBeat = 0.0;
    uint64_t sequence = 0;
    SessionCommandKind kind = SessionCommandKind::LaunchColumn;
    int layer = -1;
    int column = -1;
};

/// Headless Session transport/launch controller (G4.2/G4.4). No Qt or OBS dependencies:
/// time enters only through `nowBeat` so behaviour is deterministic and unit-testable.
/// The host UI still owns the current tick path; wiring this controller into the UI
/// tick is G4.3 (next sprint) and Timeline override uses `overrideLayer` / `scheduleAt`.
class SessionController {
public:
    explicit SessionController(int layerCount = 0);

    void setLayerCount(int layerCount);
    int layerCount() const { return static_cast<int>(layers_.size()); }
    void configureLayer(int layer, SessionLayerConfig config);
    void setCell(int layer, int column, const SessionCellInfo& cell);

    void setLaunchQuantise(LaunchQuantise quantise, double beatsPerBar = 4.0);
    LaunchQuantise launchQuantise() const { return quantise_; }
    double beatsPerBar() const { return beatsPerBar_; }
    void setTransportPaused(bool paused) { transportPaused_ = paused; }
    bool transportPaused() const { return transportPaused_; }
    /// When true (G2.4), queued Session boundaries are executed externally by the audio
    /// engine scheduler through `applyTransportEvent`; `advance` no longer fires them from
    /// the UI beat. When false (audio engine unavailable), `advance` keeps the wall-clock
    /// fallback boundary check.
    void setExternalBoundaryExecution(bool external) { externalBoundary_ = external; }
    bool externalBoundaryExecution() const { return externalBoundary_; }
    /// Deterministic seed for autopilot Random/Bag picks (tests); default is fixed too.
    void setRandomSeed(uint32_t seed) { rng_.seed(seed); }

    // --- Commands (UI / Timeline / MCP call these) -------------------------
    void launchColumn(int column, double nowBeat,
                      const std::function<bool(int)>& allowLayer = {});
    void triggerCell(int layer, int column, double nowBeat);
    void scheduleAt(double atBeat, SessionCommandKind kind, int layer, int column);
    void stopAll(double nowBeat);
    void clearLayer(int layer);
    void stopLayer(int layer);

    // --- Runtime notifications / Timeline hook -----------------------------
    void notifyEnded(int layer, uint64_t clipId, double nowBeat, double nowSeconds = -1.0);
    /// G2.3/G2.4: executes a boundary event fired by the audio engine scheduler at its
    /// exact beat. Returns true when the layer had a matching queued action and it ran.
    bool applyTransportEvent(SessionBoundaryKind kind, int layer, int target, double atBeat,
                             double nowSeconds = -1.0);
    /// G4.3: autopilot walk (OnEnd or Beats/Seconds duration) owned by the controller.
    void advanceAutopilot(int layer, double nowBeat, double nowSeconds = -1.0);
    void notifyError(int layer, uint64_t clipId, const std::string& message, double nowBeat);
    /// Timeline override hook: force a layer to play a placement's clip immediately,
    /// bypassing Session queues for that layer. Session manual launch remains authoritative
    /// until a later placement boundary (v0.3 contract).
    void overrideLayer(int layer, int column, uint64_t clipId, double nowBeat);

    // --- Time advance -------------------------------------------------------
    /// Processes scheduled commands and queued boundaries due at `nowBeat`, then returns
    /// all events emitted since the previous advance (also drains queued command events).
    std::vector<SessionEvent> advance(double nowBeat, double nowSeconds = -1.0);

    const SessionLayerState& layerState(int layer) const;
    /// Imports host runtime state before a command/advance (used by the v0.2 bridge in
    /// the application window while LayerRuntime stays the render-facing mirror).
    void setLayerState(int layer, const SessionLayerState& state);
    int activeColumn() const { return activeColumn_; }
    int queuedColumn() const { return queuedColumn_; }
    size_t pendingScheduledCommands() const { return scheduled_.size(); }

private:
    SessionCellInfo cellAt(int layer, int column) const;
    bool hasCell(int layer, int column) const;
    void activateLayer(int layer, int column, uint64_t clipId, double beat,
                       const std::string& detail = {}, bool fromColumn = false);
    void stopLayerInternal(int layer, double beat, SessionEventType type);
    void applyColumnImmediate(int column, double beat,
                             const std::function<bool(int)>& allowLayer = {});
    void applyTriggerNow(int layer, int column, double beat);
    void cancelAllQueues();
    void updateQueuedColumnIndicator();
    double random01();

    std::vector<SessionLayerConfig> layers_;
    std::vector<SessionLayerState> states_;
    std::vector<SessionEvent> events_;
    std::vector<ScheduledSessionCommand> scheduled_;
    uint64_t nextSequence_ = 1;
    LaunchQuantise quantise_ = LaunchQuantise::Off;
    double beatsPerBar_ = 4.0;
    bool transportPaused_ = false;
    bool externalBoundary_ = false;
    int activeColumn_ = -1;
    int queuedColumn_ = -1;
    double nowSeconds_ = 0.0;
    std::mt19937 rng_{0x524F4E41u};
    std::vector<std::vector<int>> autopilotBags_;
};

} // namespace rona::core
