#pragma once

#include <cstdint>
#include <vector>

#include "rona/domain/timeline.h"

namespace rona::core {

struct Composition;

/// Song transport clock in Timeline ticks (PPQ 1920). Sample-accurate for audio callbacks:
/// `advanceFrames(frames)` moves by exactly `frames * ticksPerFrame()` so a 48 kHz render
/// block reaches placement boundaries at the same sample every time. Supports pause, seek
/// and a loop region; the fractional tick position is preserved across loop wraps.
class SongClock {
public:
    explicit SongClock(int ppq = kTimelinePpq, double bpm = 120.0,
                       int sampleRate = 48000);

    int ppq() const { return ppq_; }
    double bpm() const { return bpm_; }
    int sampleRate() const { return sampleRate_; }
    void setBpm(double bpm);
    void setSampleRate(int sampleRate);

    bool playing() const { return playing_; }
    void play() { playing_ = true; }
    void pause() { playing_ = false; }
    void setPlaying(bool playing) { playing_ = playing; }

    void setLoop(const TimelineLoop& loop);
    const TimelineLoop& loop() const { return loop_; }

    /// Current position: integer tick (floor, with a tiny tolerance so exact frame counts
    /// such as 1 s @ 120 BPM land on tick 3840 instead of 3839), double ticks, beats and
    /// seconds. `seconds()` is wall time since the start, not tick/BPM.
    int64_t tick() const;
    double ticks() const { return positionTicks_; }
    double beat() const { return ticksToBeats(positionTicks_); }
    double seconds() const;

    double ticksPerFrame() const;
    double ticksPerSecond() const;
    double secondsPerTick() const;
    double ticksToBeats(double ticks) const;
    double ticksToSeconds(double ticks) const;

    /// Seeks to a tick (clamped to >= 0; wrapped into the loop when loop enabled and the
    /// target is past loop end). Clears fractional residue.
    void seekTick(int64_t tick);
    void seekBeat(double beat) { seekTick(timelineBeatToTicks(beat)); }

    /// Advances by `frames` audio frames while playing. Returns the integer tick reached.
    /// When the loop is enabled and the position crosses loop end, the overrun wraps to
    /// loop start (fraction preserved) and one wrap is reported in `wrapped` when non-null.
    /// Multiple wraps in a single huge block are folded with modulo; `wrapped` counts them.
    int64_t advanceFrames(int frames, int* wrapped = nullptr);

    /// Advances by an arbitrary positive tick delta (used when following the sample-accurate
    /// master transport beat). Loop wrapping behaves exactly like advanceFrames().
    int64_t advanceTicks(double deltaTicks, int* wrapped = nullptr);

private:
    int ppq_ = kTimelinePpq;
    double bpm_ = 120.0;
    int sampleRate_ = 48000;
    double positionTicks_ = 0.0;
    bool playing_ = false;
    TimelineLoop loop_;
    double elapsedSeconds_ = 0.0;
};

/// Boundary event emitted by TimelinePlayer when a placement starts or stops.
struct TimelinePlaybackEvent {
    enum class Kind { Started, Stopped, Seeked, Looped, PageSwitched };
    Kind kind = Kind::Started;
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    uint64_t layerId = 0;
    int layerIndex = -1;
    int64_t tick = 0;
    /// Clip-local tick for Started/Seeked: offsetTick + max(0, tick - startTick).
    int64_t clipTick = 0;
    /// PageSwitched metadata: old/new page id, page-local start tick and whether the
    /// switch was quantized at a boundary. Defaults keep existing events unchanged.
    uint64_t fromPageId = 0;
    uint64_t toPageId = 0;
    int64_t newPageTick = 0;
    bool quantized = false;
    bool operator==(const TimelinePlaybackEvent&) const = default;
};

/// Pure Timeline playback state machine (v0.3 M2 core). Given song ticks advancing from a
/// SongClock it tracks which placements are active per layer and reports deterministic
/// Started/Stopped/Looped boundary events. No Qt/OBS/audio dependencies, so the scheduler
/// can be unit-tested and later driven from the audio callback.
class TimelinePlayer {
public:
    TimelinePlayer() = default;
    explicit TimelinePlayer(const Composition& composition) { configure(composition); }

    /// Replaces placements/layers/loop/clip names from a composition snapshot. Active
    /// playback state is cleared (call seek() to (re)start).
    void configure(const Composition& composition);
    /// Same as configure(composition) but from an explicit Timeline page + layer id order
    /// (used by TimelinePlayback page switching). Active state is cleared.
    void configureTimeline(const Timeline& timeline, const std::vector<uint64_t>& layerIds);
    void setLoop(const TimelineLoop& loop) { loop_ = loop; }
    const TimelineLoop& loop() const { return loop_; }
    const Timeline& timeline() const { return timeline_; }
    int64_t durationTicks() const { return timeline_.durationTicks(); }

    /// Resets active placements to the set sounding at `tick` and emits Started events for
    /// them (or Stopped then Started when jumping away from a previous position).
    std::vector<TimelinePlaybackEvent> seek(int64_t tick);

    /// Advances the song position from the current tick to `newTick`. Placements entering
    /// [oldTick, newTick] emit Started at their start tick; placements leaving emit Stopped
    /// at their end tick. Loop wrap emits Looped, stops the active set, then starts the
    /// placements active at the wrapped tick. Boundaries are processed in tick order, then
    /// placement order (layer/start/id) so sessions are deterministic.
    std::vector<TimelinePlaybackEvent> advanceTo(int64_t newTick, bool wrapAtLoop = true,
                                                bool allowStartsAtEnd = true);

    /// Stops every active placement (emits Stopped at the current tick), clears layer
    /// overrides and repositions the player at `resetTick` (clamped >= 0) without starting
    /// anything. Used by Timeline stop/transport reset.
    std::vector<TimelinePlaybackEvent> stop(int64_t resetTick = 0);

    int64_t tick() const { return tick_; }
    bool isActive(uint64_t placementId) const;
    std::vector<uint64_t> activePlacementIds() const;
    /// Active placements at the current tick, sorted like timelineSnapshot (layer row,
    /// then start tick, then placement id).
    TimelineSnapshot snapshot() const;

    /// Session-over-Timeline override: manual Session launch on `layerId` suppresses
    /// Timeline events for that layer until the next placement boundary on that layer;
    /// at that boundary the Timeline takes over again.
    void overrideLayer(uint64_t layerId);
    void clearLayerOverride(uint64_t layerId);
    bool isLayerOverridden(uint64_t layerId) const;

    struct PlacementInfo {
        Placement placement;
        int layerIndex = -1;
    };

private:
    void rebuildSorted();
    std::vector<TimelinePlaybackEvent> syncAt(int64_t tick, bool emitStops);
    TimelinePlaybackEvent eventFor(const PlacementInfo& info, TimelinePlaybackEvent::Kind kind,
                                   int64_t tick) const;
    const PlacementInfo* infoFor(uint64_t placementId) const;

    Timeline timeline_;
    std::vector<PlacementInfo> sorted_; // start tick, layer index, id
    std::vector<PlacementInfo> all_;
    TimelineLoop loop_;
    int64_t tick_ = 0;
    bool seeded_ = false;
    std::vector<uint64_t> active_; // sorted placement ids
    std::vector<uint64_t> overriddenLayers_;
    std::vector<uint64_t> layerOrder_;
};

/// Pure helper mirroring the M2 acceptance check: given a song clock (ticks) and a block
/// size in frames, returns the block-relative frame offset of the first boundary tick in
/// (blockStartTick, blockEndTick], or -1 when no boundary is crossed. Offset is clamped to
/// [0, blockFrames-1]. Used to schedule launches on the exact sample inside an audio block.
int firstBoundaryOffsetFrames(double blockStartTicks, int blockFrames,
                              double ticksPerFrame, int64_t boundaryTick);

/// Combined Timeline transport state machine (v0.3 M2): SongClock + TimelinePlayer with
/// the locked Session <-> Timeline rules:
/// - `play()` seeds placements already active at the current song tick (or resumes a
///   paused playback without emitting duplicate Started events).
/// - `stop()` stops every Timeline-driven placement, clears overrides, pauses the song clock
///   and resets the playhead to loop start (when loop enabled) or 0. Session overrides are
///   independent of Timeline stop and remain controlled by Session.
/// - `seek()` stops old placements, starts the set active at the new tick and clears layer
///   overrides (a seek is an explicit transport jump).
/// - Manual Session launches call `overrideLayer(layerId)`: Timeline events for that layer
///   are suppressed until the next placement boundary on that layer (or a Timeline seek /
///   stop / explicit clearLayerOverride()).
/// - Without loop enabled the playhead stops at timeline durationTicks() and pauses.
/// All methods are UI/host-thread calls; the class is headless (no Qt/OBS/audio deps).
class TimelinePlayback {
public:
    TimelinePlayback() = default;

    void configure(const Composition& composition);
    void setBpm(double bpm);
    void setSampleRate(int sampleRate);
    void setLoop(const TimelineLoop& loop);

    bool playing() const { return clock_.playing(); }
    double bpm() const { return clock_.bpm(); }
    int64_t tick() const { return player_.tick(); }
    /// Active Timeline page id (0 for legacy single-timeline compositions).
    uint64_t pageId() const { return pageId_; }
    bool hasPage(uint64_t pageId) const;
    std::vector<uint64_t> pageIds() const;
    bool pageSwitchPending() const { return pendingPageId_ != 0; }
    uint64_t pendingPageId() const { return pendingPageId_; }
    int64_t pendingPageSwitchTick() const { return pendingBoundaryTick_; }
    double beat() const { return timelineTicksToBeat(player_.tick()); }
    double ticks() const { return clock_.ticks(); }
    int64_t durationTicks() const { return player_.durationTicks(); }
    const Timeline& timeline() const { return player_.timeline(); }
    const TimelineLoop& loop() const { return player_.loop(); }

    /// Starts/resumes song playback. Returns Started events for placements already active
    /// at the current tick when seeding for the first time.
    std::vector<TimelinePlaybackEvent> play();
    /// Pauses the song clock without stopping active placements (resume via play()).
    void pause();
    /// Stops active placements, clears overrides, pauses and resets playhead to loop start/0.
    std::vector<TimelinePlaybackEvent> stop();
    /// Explicit transport jump; wraps into loop when enabled, emits Stopped/Started events.
    std::vector<TimelinePlaybackEvent> seek(int64_t tick);
    /// Switches page immediately (stopped or playing) or queues the switch at the next bar
    /// boundary / old-page loop end when quantized && playing. Emits Stopped old page,
    /// PageSwitched, and Started new page (when playing) from the new page start tick.
    std::vector<TimelinePlaybackEvent> requestPageSwitch(uint64_t pageId, bool quantized = true);
    std::vector<TimelinePlaybackEvent> switchPage(uint64_t pageId);
    /// Cancels a queued (quantized) page switch without changing the active page.
    void cancelPendingPageSwitch() {
        pendingPageId_ = 0;
        pendingBoundaryTick_ = 0;
    }

    /// Interactive scrub (Timeline ruler drag). `beginScrub()` holds the song clock and
    /// remembers the playing state; `scrubTo(tick)` re-seats the active placement set at
    /// that tick (clearing overrides, emitting Stopped/Started events so media seeks to the
    /// local placement offset); `endScrub()` restores the pre-scrub playing state so
    /// playback resumes from the last scrub tick without re-emitting Started events.
    bool scrubbing() const { return scrubbing_; }
    void beginScrub();
    std::vector<TimelinePlaybackEvent> scrubTo(int64_t tick);
    void endScrub();

    /// Advances the song by ticks/beats/frames while playing. Loop wraps emit Looped and
    /// reseed placements; without loop the playhead clamps to durationTicks() and pauses.
    std::vector<TimelinePlaybackEvent> advanceTicks(double deltaTicks, int* wrapped = nullptr);
    std::vector<TimelinePlaybackEvent> advanceBeats(double deltaBeats, int* wrapped = nullptr);
    std::vector<TimelinePlaybackEvent> advanceFrames(int frames, int* wrapped = nullptr);

    void overrideLayer(uint64_t layerId);
    void clearLayerOverride(uint64_t layerId);
    bool isLayerOverridden(uint64_t layerId) const { return player_.isLayerOverridden(layerId); }

    TimelineSnapshot snapshot() const { return player_.snapshot(); }
    std::vector<uint64_t> activePlacementIds() const { return player_.activePlacementIds(); }

private:
    struct PageEntry {
        uint64_t id = 0;
        Timeline timeline;
    };
    const PageEntry* findPage(uint64_t pageId) const;
    static int64_t pageStartTick(const Timeline& timeline);
    std::vector<TimelinePlaybackEvent> performPageSwitch(uint64_t targetPageId,
                                                         int64_t atTick, bool quantized,
                                                         bool advanceOld);

    SongClock clock_;
    TimelinePlayer player_;
    std::vector<uint64_t> layerIds_;
    std::vector<PageEntry> pages_;
    uint64_t pageId_ = 0;
    uint64_t pendingPageId_ = 0;
    int64_t pendingBoundaryTick_ = 0;
    bool seeded_ = false;
    bool scrubbing_ = false;
    bool playBeforeScrub_ = false;
};

} // namespace rona::core
