#pragma once

#include <QWidget>

class QKeyEvent;
class QLabel;
class QPushButton;

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "rona/domain/timeline.h"

namespace rona::ui {

class TimelineCanvas;

/// v0.3 M3 Timeline dock panel: ruler, layer rows, placement blocks, playhead, zoom and
/// drag/drop from the Session grid. Read-only for existing blocks (editing is M4); clicking
/// the ruler seeks, double-click adds the selected Session clip at the playhead, and a
/// Session clip cell dragged from the grid lands as a new placement on the target row.
class TimelinePanel : public QWidget {
public:
    explicit TimelinePanel(QWidget* parent = nullptr);

    /// Snapshot of the composition timeline to display (called after load/save/edits).
    void setComposition(const core::Composition& composition);
    void setPlayheadTick(int64_t tick);
    void setPlaying(bool playing);
    bool playing() const { return playing_; }
    int64_t playheadTick() const { return playheadTick_; }
    int64_t durationTicks() const;
    void setSelectedRow(int row);
    int selectedRow() const { return selectedRow_; }
    void setZoom(double pxPerTick);
    double zoom() const { return pxPerTick_; }
    void fitToWidth();

    /// Ruler drag scrub: press begins, moves report snapped ticks, release ends.
    std::function<void()> onScrubBegin;
    std::function<void(int64_t tick)> onScrub;
    std::function<void(int64_t tick)> onScrubEnd;
    /// Toolbar Play/Stop button or Space while the Timeline panel has focus.
    std::function<void()> onToggleTransport;
    /// Toolbar "Add at Playhead" or double-click on a row: add the selected Session clip.
    std::function<void(int layerRow, int64_t tick)> onAddAtPlayhead;
    /// A Session clip was dropped from the grid: (session layer, session column,
    /// timeline layer row, start tick).
    std::function<void(int, int, int, int64_t)> onDropSessionClip;

    // Visual test hook: optional standalone capture target.
    QSize sizeHint() const override { return QSize(720, 220); }

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    friend class TimelineCanvas;

    struct LayerRow {
        uint64_t id = 0;
        std::string name;
        int color = 0;
    };

    void beginScrubFromCanvas(int64_t tick);
    void continueScrubFromCanvas(int64_t tick);
    void endScrubFromCanvas();
    void toggleTransportFromCanvas();
    void addAtFromCanvas(int layerRow, int64_t tick);
    void dropClip(int sessionLayer, int sessionColumn, int row, int64_t tick);
    void refreshCaption();
    void updatePlayButton();

    std::vector<LayerRow> rows_;
    std::vector<core::Placement> placements_;
    std::map<uint64_t, std::string> clipNames_;
    core::TimelineLoop loop_;
    int64_t playheadTick_ = 0;
    uint64_t selectedPlacementId_ = 0;
    int selectedRow_ = 0;
    double pxPerTick_ = 0.03;
    bool playing_ = false;
    bool draggingPlayhead_ = false;
    TimelineCanvas* canvas_ = nullptr;
    QLabel* caption_ = nullptr;
    QPushButton* playButton_ = nullptr;
};

} // namespace rona::ui
