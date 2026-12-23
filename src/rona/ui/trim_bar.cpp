#include "rona/ui/trim_bar.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

#include "rona/ui/theme.h"

namespace rona::ui {

TrimBar::TrimBar(QWidget* parent) : QWidget(parent) {
    // The timeline is the row: a tight track with only enough room above it for the cue
    // markers and the playhead knob. A taller band looked like an empty row and left the
    // playhead floating over it.
    setFixedHeight(30);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setToolTip(QStringLiteral(
        "Drag the playhead to seek; drag In/Out to trim; drag the green Start marker to "
        "set where playback begins. With BPM snap on, Out follows the beat grid (hold Alt "
        "to bypass)"));
}

void TrimBar::setSnapGrid(double gridSeconds, bool enabled) {
    const double nextGrid = std::max(0.0, gridSeconds);
    const bool nextEnabled = enabled && nextGrid > 1e-6;
    if (std::fabs(snapGrid_ - nextGrid) < 1e-6 && snapEnabled_ == nextEnabled) return;
    snapGrid_ = nextGrid;
    snapEnabled_ = nextEnabled;
    update();
}

void TrimBar::setDuration(double seconds) {
    const double nextDur = std::max(0.0, seconds);
    double nextIn = in_;
    double nextOut = out_;
    if (nextDur > 0.0) {
        nextIn = std::clamp(nextIn, 0.0, nextDur);
        nextOut = std::clamp(nextOut > 0.0 ? nextOut : nextDur, 0.0, nextDur);
        if (nextOut <= nextIn) nextOut = std::min(nextDur, nextIn + 0.05);
    }
    if (std::fabs(duration_ - nextDur) < 1e-4 && std::fabs(in_ - nextIn) < 1e-4 &&
        std::fabs(out_ - nextOut) < 1e-4)
        return;
    duration_ = nextDur;
    in_ = nextIn;
    out_ = nextOut;
    update();
}

void TrimBar::setRange(double in_point, double out_point) {
    double nextIn = std::max(0.0, in_point);
    double nextOut = out_point > 0.0 ? out_point : duration_;
    if (duration_ > 0.0) {
        nextIn = std::clamp(nextIn, 0.0, duration_);
        nextOut = std::clamp(nextOut, 0.0, duration_);
        if (nextOut <= nextIn) nextOut = std::min(duration_, nextIn + 0.05);
    }
    double nextStart = start_;
    if (nextStart >= 0.0) {
        nextStart = std::clamp(nextStart, nextIn, nextOut);
        if (nextStart - nextIn < 0.01) nextStart = -1.0;
    }
    if (std::fabs(in_ - nextIn) < 1e-4 && std::fabs(out_ - nextOut) < 1e-4 &&
        std::fabs(start_ - nextStart) < 1e-4)
        return;
    in_ = nextIn;
    out_ = nextOut;
    start_ = nextStart;
    update();
}

void TrimBar::setPlayhead(double seconds) {
    const double next = std::max(0.0, seconds);
    if (std::fabs(playhead_ - next) < 1e-3) return;
    playhead_ = next;
    update();
}

void TrimBar::setStart(double seconds) {
    double next = seconds;
    if (next >= 0.0) {
        if (duration_ > 0.0) {
            next = std::clamp(next, in_, out_);
        } else {
            next = std::clamp(next, 0.0, std::max(0.0, duration_));
        }
        if (next - in_ < 0.01) next = -1.0; // same spot as In: no separate marker
    } else {
        next = -1.0;
    }
    if (std::fabs(start_ - next) < 1e-4) return;
    start_ = next;
    update();
}

void TrimBar::setCuePoints(const std::vector<float>& cues) {
    if (cues_ == cues) return;
    cues_ = cues;
    update();
}

double TrimBar::xFor(double seconds) const {
    if (duration_ <= 0.0) return 0.0;
    return width() * std::clamp(seconds / duration_, 0.0, 1.0);
}

double TrimBar::timeFor(double x) const {
    if (duration_ <= 0.0 || width() <= 0) return 0.0;
    return std::clamp(x / width(), 0.0, 1.0) * duration_;
}

int TrimBar::cueNear(double x, double tolerance) const {
    for (size_t i = 0; i < cues_.size(); ++i) {
        if (std::fabs(xFor(cues_[i]) - x) <= tolerance) return static_cast<int>(i);
    }
    return -1;
}

void TrimBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF track(1.0, 6.0, width() - 2.0, height() - 10.0);
    painter.setPen(QPen(ui::themedColor("#26262A"), 1.0));
    painter.setBrush(ui::themedColor("#0C0C0E"));
    painter.drawRoundedRect(track, 3.0, 3.0);

    if (duration_ <= 0.0) {
        painter.setPen(ui::themedColor("#6E6E73"));
        painter.drawText(track, Qt::AlignCenter, QStringLiteral("no media"));
        return;
    }

    // Trim region.
    QRectF region(track.left() + track.width() * in_ / duration_, track.top() + 1.0,
                  track.width() * (out_ - in_) / duration_, track.height() - 2.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ui::themedColor(QColor(79, 230, 218, 40)));
    painter.drawRect(region);

    // Beat grid ticks while BPM snap is active (kept sparse for very long clips).
    if (snapEnabled_ && snapGrid_ > 1e-6 && duration_ / snapGrid_ <= 240.0) {
        painter.setPen(QPen(ui::themedColor(QColor(255, 255, 255, 44)), 1.0));
        for (double tick = 0.0; tick <= duration_ + 1e-6; tick += snapGrid_) {
            const double x = xFor(tick);
            painter.drawLine(QPointF(x, track.top() + 1.0), QPointF(x, track.top() + 6.0));
        }
    }

    // Cue markers.
    painter.setBrush(ui::themedColor("#FF9F0A"));
    for (float cue : cues_) {
        const double x = xFor(cue);
        QPolygonF diamond;
        diamond << QPointF(x, 1.0) << QPointF(x + 5.0, 6.0) << QPointF(x, 11.0)
                << QPointF(x - 5.0, 6.0);
        painter.drawPolygon(diamond);
    }

    // Playback start/cue marker: a lime flag different from the trim handles and the white
    // playhead. Dragging it changes where the clip begins without moving In/Out.
    if (start_ >= 0.0 && std::fabs(start_ - in_) >= 0.01) {
        const double x = xFor(start_);
        const QColor pipe = QColor(166, 255, 92);
        painter.setPen(QPen(pipe, 2.0, Qt::DashLine));
        painter.drawLine(QPointF(x, track.top()), QPointF(x, track.bottom()));
        painter.setPen(Qt::NoPen);
        painter.setBrush(pipe);
        QPolygonF flag;
        flag << QPointF(x, track.top() + 3.0) << QPointF(x + 9.0, track.top() + 7.5)
             << QPointF(x, track.top() + 12.0);
        painter.drawPolygon(flag);
    }

    // In/out handles. In = theme accent, out = magenta so the trim bounds stay readable even
    // when the playhead sits on top of them.
    const QColor accent = token("accent");
    painter.setPen(QPen(accent, 3.0));
    painter.drawLine(QPointF(xFor(in_), track.top()), QPointF(xFor(in_), track.bottom()));
    painter.setPen(QPen(ui::themedColor("#FF6EC7"), 3.0));
    painter.drawLine(QPointF(xFor(out_), track.top()), QPointF(xFor(out_), track.bottom()));
    painter.setPen(Qt::NoPen);
    painter.setBrush(accent);
    painter.drawRect(QRectF(xFor(in_) - 3.0, track.top() - 3.0, 6.0, 5.0));
    painter.setBrush(ui::themedColor("#FF6EC7"));
    painter.drawRect(QRectF(xFor(out_) - 3.0, track.bottom() - 2.0, 6.0, 5.0));

    // Playhead, anchored to the track (the knob sits on its top edge).
    if (playhead_ >= 0.0) {
        // (start marker is painted before In/Out above)
        const double x = xFor(playhead_);
        painter.setPen(QPen(ui::themedColor("#F2F2F7"), 1.5));
        painter.drawLine(QPointF(x, track.top() - 1.0),
                         QPointF(x, track.bottom() + 1.0));
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor("#F2F2F7"));
        painter.drawEllipse(QPointF(x, track.top() - 1.0), 3.5, 3.5);
    }
}

void TrimBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || duration_ <= 0.0) return;
    const double x = event->position().x();
    const double inX = xFor(in_);
    const double outX = xFor(out_);

    // Grab the In or Out trim marker only when clicking near the actual handle position.
    if (std::fabs(x - inX) <= 7.0) {
        drag_ = DragIn;
        return;
    }
    if (std::fabs(x - outX) <= 7.0) {
        drag_ = DragOut;
        return;
    }
    if (start_ >= 0.0 && std::fabs(x - xFor(start_)) <= 8.0) {
        drag_ = DragStart;
        return;
    }
    const int cue = cueNear(x, 6.0);
    if (cue >= 0) {
        drag_ = DragCue;
        dragCueIndex_ = cue;
        if (onSeek) onSeek(cues_[static_cast<size_t>(cue)]);
        return;
    }
    drag_ = DragPlayhead;
    if (onScrub) onScrub(true);
    if (onSeek) onSeek(timeFor(x));
}

void TrimBar::mouseMoveEvent(QMouseEvent* event) {
    if (drag_ == DragNone || duration_ <= 0.0) return;
    const double time = timeFor(event->position().x());
    const bool snap = snapEnabled_ && snapGrid_ > 1e-6 &&
                      !event->modifiers().testFlag(Qt::AltModifier);
    if (drag_ == DragIn) {
        double next = std::clamp(time, 0.0, std::max(0.0, out_ - 0.05));
        if (snap) {
            const double steps = std::round(next / snapGrid_);
            next = std::clamp(steps * snapGrid_, 0.0, std::max(0.0, out_ - 0.05));
        }
        in_ = next;
        update();
        if (onRangeChanged) onRangeChanged(in_, out_, true);
    } else if (drag_ == DragOut) {
        double next = std::clamp(time, in_ + 0.05, duration_);
        if (snap) {
            // Out snaps to a whole number of beat-grid steps measured from In, so the loop
            // duration is always an exact number of beats and repeats stay on beat.
            const double minSteps = std::max(1.0, std::ceil(0.05 / snapGrid_));
            double steps = std::max(minSteps, std::round((next - in_) / snapGrid_));
            while (steps > minSteps && in_ + steps * snapGrid_ > duration_ + 1e-9) steps -= 1.0;
            const double snapped = in_ + steps * snapGrid_;
            const double low = std::min(duration_, in_ + 0.05);
            next = std::clamp(snapped, low, duration_);
        }
        out_ = next;
        update();
        if (onRangeChanged) onRangeChanged(in_, out_, false);
    } else if (drag_ == DragStart) {
        start_ = std::clamp(time, in_, out_);
        update();
        if (onStartChanged) onStartChanged(start_);
    } else if (drag_ == DragCue) {
        if (dragCueIndex_ >= 0 && dragCueIndex_ < static_cast<int>(cues_.size())) {
            const size_t index = static_cast<size_t>(dragCueIndex_);
            const double lower =
                index > 0 ? static_cast<double>(cues_[index - 1]) : 0.0;
            const double upper = index + 1 < cues_.size()
                                     ? static_cast<double>(cues_[index + 1])
                                     : duration_;
            double next = std::clamp(time, 0.0, duration_);
            if (upper - lower > 1e-6) {
                const double gap = std::min(0.02, (upper - lower) * 0.25);
                next = std::clamp(next, lower + gap, upper - gap);
            } else {
                next = static_cast<double>(cues_[index]);
            }
            cues_[index] = static_cast<float>(next);
            update();
            if (onCueMoved) onCueMoved(dragCueIndex_, next, false);
        }
    } else {
        playhead_ = time;
        update();
        if (onSeek) onSeek(time);
    }
}

void TrimBar::mouseReleaseEvent(QMouseEvent*) {
    const bool wasScrub = drag_ == DragPlayhead;
    const bool wasCue = drag_ == DragCue;
    const int cueIndex = dragCueIndex_;
    const double cueSeconds =
        (cueIndex >= 0 && cueIndex < static_cast<int>(cues_.size()))
            ? static_cast<double>(cues_[static_cast<size_t>(cueIndex)])
            : 0.0;
    drag_ = DragNone;
    dragCueIndex_ = -1;
    if (wasScrub && onScrub) onScrub(false);
    if (wasCue && onCueMoved && cueIndex >= 0 && cueIndex < static_cast<int>(cues_.size()))
        onCueMoved(cueIndex, cueSeconds, true);
}

void TrimBar::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || duration_ <= 0.0) return;
    const double time = timeFor(event->position().x());
    if (onCueToggled) onCueToggled(time);
}

} // namespace rona::ui
