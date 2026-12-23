#pragma once

#include <QWidget>

#include <functional>
#include <vector>

namespace rona::ui {

/// Timeline scrubber for a clip transport: trim In/Out handles, playhead, and cue markers.
/// Values are seconds within [0, duration]. Click/drag scrubs; double-click toggles a cue.
class TrimBar : public QWidget {
    Q_OBJECT

public:
    explicit TrimBar(QWidget* parent = nullptr);

    void setDuration(double seconds);
    void setRange(double in_point, double out_point);
    void setPlayhead(double seconds);
    /// Playback start/cue marker (source seconds). Negative hides it (start follows In).
    void setStart(double seconds);
    void setCuePoints(const std::vector<float>& cues);
    /// Musical snapping while dragging In/Out: In snaps to multiples of gridSeconds, Out
    /// snaps to a whole number of grid steps from In (so a loop spans exact beats). Hold
    /// Alt while dragging to bypass the snap.
    void setSnapGrid(double gridSeconds, bool enabled);
    double duration() const { return duration_; }

    bool isDragging() const { return drag_ != DragNone; }
    bool isScrubbing() const { return drag_ == DragPlayhead; }

    std::function<void(double, double, bool)> onRangeChanged;
    std::function<void(double)> onSeek;
    std::function<void(bool)> onScrub;
    std::function<void(double)> onCueToggled;
    /// Called while an orange cue marker is dragged: (index, seconds, commit).
    std::function<void(int, double, bool)> onCueMoved;
    /// Called while the green Start/Cue marker is dragged (seconds, clamped to In/Out).
    std::function<void(double)> onStartChanged;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;

private:
    double xFor(double seconds) const;
    double timeFor(double x) const;
    int cueNear(double x, double tolerance) const;

    double duration_ = 0.0;
    double in_ = 0.0;
    double out_ = 0.0;
    double playhead_ = 0.0;
    double start_ = -1.0;
    double snapGrid_ = 0.0;
    bool snapEnabled_ = false;
    std::vector<float> cues_;
    int dragCueIndex_ = -1;

    enum Drag { DragNone, DragIn, DragOut, DragPlayhead, DragStart, DragCue };
    Drag drag_ = DragNone;
};

} // namespace rona::ui
