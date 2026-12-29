#pragma once

#include <QPixmap>
#include <QWidget>

class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QPushButton;
class QScrollBar;
class QTimer;

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "nodes/modules/midi/midi_clip_data.h"
#include "rona/domain/timeline.h"

namespace rona::ui {

class TimelineCanvas;

/// Edit action requested by the Timeline panel. MainWindow applies it to the live
/// Composition through the pure M4 edit commands and commits one undo step.
enum class TimelineEditAction {
    Move,
    TrimStart,
    TrimEnd,
    Split,
    Duplicate,
    Delete,
    Nudge,
    AddMarker,
    ToggleLoop,
    SetLoop
};

struct TimelineEditRequest {
    TimelineEditAction action = TimelineEditAction::Move;
    std::vector<uint64_t> placementIds;
    uint64_t placementId = 0;
    int64_t tick = 0;        ///< target start/end/split tick, playhead, marker or loop start
    int64_t deltaTicks = 0;  ///< move/nudge delta
    int rowDelta = 0;        ///< move across Timeline layer rows
    int64_t endTick = 0;     ///< loop end for SetLoop
    bool loopEnabled = false;
    int64_t snapTicks = 0;
};

/// v0.3 M3/M4 Timeline dock panel: ruler (bars + seconds), layer rows, placement blocks,
/// markers, loop region, playhead, zoom, scrub, and clip editing (select/multi-select,
/// move across rows, trim head/tail, loop-extend, split, duplicate, delete, nudge, snap).
/// Session clips dragged from the grid land as new placements; double-click adds at a tick.
class TimelinePanel : public QWidget {
public:
    explicit TimelinePanel(QWidget* parent = nullptr);

    /// Snapshot of the composition timeline to display (called after load/save/edits).
    void setComposition(const core::Composition& composition);
    /// Current grid thumbnails keyed by clip id (shown in clip blocks, FilmCraft-style).
    void setClipThumbnails(const std::map<uint64_t, QPixmap>& thumbnails);
    /// Fast path for a single asynchronously captured still: no composition refresh.
    void updateClipThumbnail(uint64_t clipId, const QPixmap& pixmap);
    void setPlayheadTick(int64_t tick);
    void setPlaying(bool playing);
    bool playing() const { return playing_; }
    void setArmed(bool armed);
    bool armed() const { return armed_; }
    int64_t playheadTick() const { return playheadTick_; }
    int64_t durationTicks() const;
    void setSelectedRow(int row);
    int selectedRow() const { return selectedRow_; }
    /// Timeline track density: Normal (50px rows), Compact (36px), Slim (28px) — lets the
    /// dock show many more tracks like After Effects. Geometry is read by TimelineCanvas.
    enum class TrackDensity { Normal, Compact, Slim };
    void setTrackDensity(TrackDensity density);
    TrackDensity trackDensity() const { return trackDensity_; }
    void cycleTrackDensity();
    /// Collapses the timecode/caption row and page strip to a single toolbar row.
    void setHeaderCollapsed(bool collapsed);
    bool headerCollapsed() const { return headerCollapsed_; }
    /// Collapses the multitrack view into a single "Composition" summary row (all
    /// placements of every layer overlaid in one track) to save vertical space.
    void setTracksCollapsed(bool collapsed);
    bool tracksCollapsed() const { return tracksCollapsed_; }
    int rowHeight() const;
    int gutterWidth() const;
    int rulerHeight() const;
    void setZoom(double pxPerTick);
    double zoom() const { return pxPerTick_; }
    void fitToWidth();
    void updateScrollRange();
    void setScrollPx(double px);
    void setZoomAt(double pxPerTick, int64_t anchorTick, double anchorX);
    bool snapEnabled() const { return snapEnabled_; }
    bool razorMode() const { return razorMode_; }
    /// Selects a placement and its row (used after duplicate/split).
    void selectPlacement(uint64_t placementId);

    /// Ruler drag scrub: press begins, moves report snapped ticks, release ends.
    std::function<void()> onScrubBegin;
    std::function<void(int64_t tick)> onScrub;
    std::function<void(int64_t tick)> onScrubEnd;
    /// Toolbar Play/Stop button or Space while the Timeline panel has focus.
    std::function<void()> onToggleTransport;
    /// Toolbar Arm toggle: Timeline Armed vs Session Live soft transport focus.
    std::function<void()> onToggleArm;
    /// Toolbar "Add at Playhead" or double-click on a row: add the selected Session clip.
    std::function<void(int layerRow, int64_t tick)> onAddAtPlayhead;
    /// A Session clip was dropped from the grid: (session layer, session column,
    /// timeline layer row, start tick).
    std::function<void(int, int, int, int64_t)> onDropSessionClip;
    /// Editing gestures/keyboard commands (move, trim, split, duplicate, delete, nudge,
    /// markers, loop region).
    std::function<void(const TimelineEditRequest&)> onEdit;
    /// Multi-timeline page tab strip (wired to the shared timeline.page.* commands).
    std::function<void(uint64_t pageId)> onPageSwitch;
    std::function<void()> onPageAdd;
    std::function<void(uint64_t pageId)> onPageDuplicate;
    std::function<void(uint64_t pageId)> onPageRemove;
    std::function<void(uint64_t pageId, const std::string& name)> onPageRename;
    std::function<void(uint64_t pageId, int newIndex)> onPageMove;
    std::function<void(int delta)> onPageSwitchDelta;
    /// Shows a queued page switch (0 pageId clears) in the caption.
    void setPendingPageSwitch(uint64_t pageId, int64_t tick);

    // Visual test hook: optional standalone capture target.
    QSize sizeHint() const override { return QSize(720, 240); }

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    friend class TimelineCanvas;

    struct LayerRow {
        uint64_t id = 0;
        int layerIndex = 0; ///< 0-based index in Composition::layers (0 = Layer 1, bottom)
        std::string name;
        int color = 0;
    };
    struct PreviewBlock {
        uint64_t id = 0;
        uint64_t layerId = 0;
        int64_t startTick = 0;
        int64_t lengthTicks = 0;
    };
    struct PageInfo {
        uint64_t id = 0;
        std::string name;
        bool active = false;
    };
    enum class ClipKind { Generator, Video, Audio, Midi };
    struct MidiOverlay {
        std::vector<core::MidiClipNote> notes;
        float lengthBeats = 4.0f;
    };
    void pollWaveforms();

    void beginScrubFromCanvas(int64_t tick);
    void continueScrubFromCanvas(int64_t tick);
    void endScrubFromCanvas();
    void toggleTransportFromCanvas();
    void addAtFromCanvas(int layerRow, int64_t tick);
    void dropClip(int sessionLayer, int sessionColumn, int row, int64_t tick);
    void handleKey(QKeyEvent* event);
    void seekTo(int64_t tick);
    void addMarker();
    void toggleLoop();
    void toggleSnap();
    void setRazor(bool on);
    void deleteSelected();
    void duplicateSelected();
    void splitSelectedAtPlayhead();
    void nudgeSelected(int64_t deltaTicks);

    bool isSelected(uint64_t placementId) const;
    void selectOnlyPlacement(uint64_t placementId, int row);
    void togglePlacementSelection(uint64_t placementId, int row);
    void clearSelection();
    const core::Placement* findPlacement(uint64_t placementId) const;
    int rowForLayer(uint64_t layerId) const;
    int64_t snapValue(int64_t tick) const;
    int64_t snapStep() const;
    void emitEdit(TimelineEditRequest request);
    void rebuildPageStrip();
    void applyTrackDensity();
    void applyHeaderCollapsed();
    void applyTracksCollapsed();
    void refreshCaption();
    void updatePlayButton();
    void updateToolButtons();

    std::vector<LayerRow> rows_;
    std::vector<core::Placement> placements_;
    std::vector<core::TimelineMarker> markers_;
    std::map<uint64_t, std::string> clipNames_;
    std::map<uint64_t, ClipKind> clipKinds_;
    std::map<uint64_t, QPixmap> thumbnails_;
    std::map<uint64_t, MidiOverlay> midiOverlays_;
    std::map<uint64_t, std::string> audioPaths_;
    std::map<uint64_t, std::vector<float>> waveforms_;
    std::map<uint64_t, int> waveformAttempts_;
    QTimer* waveformTimer_ = nullptr;
    std::vector<PageInfo> pages_;
    std::vector<PageInfo> builtPages_;
    bool builtPagesValid_ = false;
    QHBoxLayout* pageBar_ = nullptr;
    QWidget* headerRowWidget_ = nullptr;
    QWidget* pageBarWidget_ = nullptr;
    QWidget* toolBarWidget_ = nullptr;
    QPushButton* densityButton_ = nullptr;
    QPushButton* collapseButton_ = nullptr;
    TrackDensity trackDensity_ = TrackDensity::Normal;
    bool headerCollapsed_ = false;
    bool tracksCollapsed_ = false;
    int selectedLayerHint_ = 0; ///< layer index remembered across track collapse/rebuild
    core::TimelineLoop loop_;
    float bpm_ = 120.0f;
    int64_t playheadTick_ = 0;
    std::vector<uint64_t> selectedIds_;
    uint64_t primarySelection_ = 0;
    int selectedRow_ = 0;
    double pxPerTick_ = 0.03;
    double scrollPx_ = 0.0;
    bool playing_ = false;
    bool armed_ = false;
    uint64_t pendingPageId_ = 0;
    int64_t pendingSwitchTick_ = 0;
    bool draggingPlayhead_ = false;
    bool snapEnabled_ = true;
    bool razorMode_ = false;
    bool dragActive_ = false;
    std::vector<PreviewBlock> previewBlocks_;
    TimelineCanvas* canvas_ = nullptr;
    QScrollBar* hScroll_ = nullptr;
    QLabel* timecodeLabel_ = nullptr;
    QLabel* caption_ = nullptr;
    QPushButton* playButton_ = nullptr;
    QPushButton* armButton_ = nullptr;
    QPushButton* selectButton_ = nullptr;
    QPushButton* snapButton_ = nullptr;
    QPushButton* razorButton_ = nullptr;
    QPushButton* loopButton_ = nullptr;
};

} // namespace rona::ui
