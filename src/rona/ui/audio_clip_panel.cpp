#include "rona/ui/audio_clip_panel.h"
#include "rona/ui/elided_label.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "rona/platform/paths.h"
#include "media/audio_analysis.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

constexpr double kMinRegionFrames = 256.0;
constexpr int kRulerHeight = 24;
/// Clip panel offers six numbered cue slots; the audio editor edits the same list.
constexpr size_t kMaxClipCues = 6;
constexpr double kCueDedupeSeconds = 0.2;

QString formatSeconds(double seconds) {
    if (!(seconds >= 0.0)) seconds = 0.0;
    return QStringLiteral("%1 s").arg(seconds, 0, 'f', 2);
}

QString sideButtonStyle() {
    return QStringLiteral(
        "QPushButton{background:#15181C;border:1px solid #2C3138;color:#B8C1CC;"
        "border-radius:3px;padding:2px 7px;font-size:10px;}"
        "QPushButton:hover{color:#80FFD2;border-color:#80FFD2;}"
        "QPushButton:disabled{color:#4A515B;border-color:#23272D;}");
}

QString spinStyle() {
    return QStringLiteral(
        "QDoubleSpinBox{background:#15181C;border:1px solid #2C3138;color:#D8DEE8;"
        "border-radius:3px;padding:1px 4px;font-size:10px;}"
        "QDoubleSpinBox:disabled{color:#4A515B;border-color:#23272D;}");
}

/// Wraps a single-row toolbar in a horizontal scroll area: when the dock gets narrow the
/// row scrolls instead of forcing its full minimum width onto the panel (and main window).
QScrollArea* wrapHorizontalToolRow(QWidget* parent, QHBoxLayout* row) {
    row->setContentsMargins(0, 0, 0, 0);
    auto* host = new QWidget(parent);
    host->setLayout(row);
    auto* scroll = new QScrollArea(parent);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(host);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const int barH = scroll->horizontalScrollBar()->sizeHint().height();
    scroll->setFixedHeight(host->sizeHint().height() + barH + 2);
    return scroll;
}

} // namespace

// ============================================================================
// AudioWaveformCanvas
// ============================================================================

class AudioWaveformCanvas final : public QWidget {
public:
    explicit AudioWaveformCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("audioClipCanvas"));
        setAccessibleName(QStringLiteral("Audio waveform and warp markers"));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(80);
    }

    void setPeaks(std::shared_ptr<const media::PcmClip> pcm, const media::AudioPeaks& peaks) {
        pcm_ = std::move(pcm);
        peaks_ = peaks;
        hasAudio_ = pcm_ != nullptr && peaks_.valid();
        loading_ = false;
        message_.clear();
        zoom_ = 1.0;
        scroll_ = 0.0;
        panning_ = false;
        setCursor(Qt::ArrowCursor);
        invalidateColumns();
        update();
        notifyViewChanged();
    }

    void clearAudio(const QString& message, bool loading) {
        pcm_.reset();
        peaks_ = media::AudioPeaks{};
        hasAudio_ = false;
        loading_ = loading;
        message_ = message;
        dragMode_ = DragMode::None;
        panning_ = false;
        zoom_ = 1.0;
        scroll_ = 0.0;
        invalidateColumns();
        update();
        notifyViewChanged();
    }

    void setError(const QString& message) {
        clearAudio(message, false);
    }

    void setProjectBpm(double bpm) {
        bpm_ = std::clamp(bpm > 0.0 ? bpm : 120.0, 1.0, 400.0);
    }

    void setSnapGrid(double beatsStep, bool enabled) {
        // beatsStep <= 0 selects Auto: snap to the grid step currently visible in the ruler.
        const double nextBeats = beatsStep > 0.0 ? beatsStep : 0.0;
        if (std::fabs(snapBeats_ - nextBeats) < 1e-9 && snapEnabled_ == enabled) return;
        snapBeats_ = nextBeats;
        snapEnabled_ = enabled;
        update();
    }

    /// Grid step (beats) used by the ruler at the current zoom/scroll/mode. Auto snap uses
    /// exactly this value so every dragged edge lands on a visible editor grid line.
    double gridStepBeats() const {
        const int w = std::max(1, width());
        const bool warpMap = (mode_ == 1 || mode_ == 2 || mode_ == 3) && warpReady();
        double b0 = 0.0;
        double b1 = 0.0;
        if (warpMap) {
            b0 = warpBeatAtSource(viewStartFrame());
            b1 = warpBeatAtSource(viewStartFrame() + viewFrames());
            if (b1 < b0) std::swap(b0, b1);
        } else {
            b0 = viewStartFrame() / sampleRate() * bpm_ / 60.0;
            b1 = (viewStartFrame() + viewFrames()) / sampleRate() * bpm_ / 60.0;
        }
        const double visibleBeats = std::max(1e-6, b1 - b0);
        static const double steps[] = {0.125, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0,
                                       16.0,  32.0, 64.0, 128.0, 256.0};
        for (double candidate : steps) {
            if (candidate * w / visibleBeats >= 42.0) return candidate;
        }
        return steps[sizeof(steps) / sizeof(steps[0]) - 1];
    }

    double activeSnapBeats() const {
        return snapBeats_ > 1e-9 ? snapBeats_ : gridStepBeats();
    }

    void setMode(int mode) {
        mode_ = std::clamp(mode, 0, 3);
        envelopeDrag_ = -1;
        dragMode_ = DragMode::None;
        cueDragIndex_ = -1;
        warpDragKind_ = WarpDrag::None;
        warpDragIndex_ = -1;
        panning_ = false;
        setCursor(mode_ == 1 ? Qt::CrossCursor : Qt::ArrowCursor);
        update();
    }
    void setWarp(bool enabled, const std::string& mode, double bpm,
                 const std::vector<core::AudioWarpMarker>& markers, double playStart,
                 double playEnd, double warpBeats) {
        warpEnabled_ = enabled;
        warpMode_ = mode;
        warpBpm_ = bpm > 0.0 ? bpm : 120.0;
        warpMarkers_ = markers;
        warpPlayStart_ = playStart;
        warpPlayEnd_ = playEnd;
        warpBeats_ = warpBeats;
        if (!warpReady()) {
            warpDragKind_ = WarpDrag::None;
            warpDragIndex_ = -1;
        }
        update();
    }
    void setEnvelopeTarget(int target) {
        envelopeTarget_ = std::clamp(target, 0, 1);
        envelopeDrag_ = -1;
        update();
    }
    void setEnvelopePoints(const std::vector<core::AudioEnvelopePoint>& points) {
        envelopePoints_ = points;
        update();
    }
    void setAdsr(const core::AudioAdsr& adsr) {
        adsr_ = adsr;
        update();
    }
    void setClipLengthBeats(double beats) {
        clipLengthBeats_ = std::max(0.25, beats);
        update();
    }
    void setCuePoints(const std::vector<float>& cues) {
        cuePoints_ = cues;
        update();
    }

    void setRegionFrames(double startFrame, double endFrame) {
        if (!hasAudio_) return;
        const double total = totalFrames();
        regionStart_ = std::clamp(startFrame, 0.0, total);
        regionEnd_ = std::clamp(endFrame, regionStart_, total);
        if (regionEnd_ < regionStart_) regionEnd_ = regionStart_;
        update();
    }

    double regionStart() const { return regionStart_; }
    double regionEnd() const { return regionEnd_; }
    bool dragging() const {
        return dragMode_ != DragMode::None || envelopeDrag_ >= 0 ||
               warpDragKind_ != WarpDrag::None || cueDragIndex_ >= 0;
    }

    void setPlayhead(double seconds, bool playing) {
        if (std::fabs(playheadSeconds_ - seconds) < 0.0005 && playheadPlaying_ == playing)
            return;
        playheadSeconds_ = seconds;
        playheadPlaying_ = playing;
        update();
    }

    void zoomBy(double factor, double anchorNorm = 0.5) {
        if (!hasAudio_ || !(factor > 0.0)) return;
        const double total = totalFrames();
        if (!(total > 0.0)) return;
        const double oldVisible = viewFrames();
        const double anchor = std::clamp(anchorNorm, 0.0, 1.0);
        const double anchorFrame = viewStartFrame() + anchor * oldVisible;
        zoom_ = std::clamp(zoom_ * factor, 1.0, 64.0);
        const double newVisible = total / zoom_;
        const double maxStart = std::max(0.0, total - newVisible);
        const double newStart = std::clamp(anchorFrame - anchor * newVisible, 0.0, maxStart);
        scroll_ = maxStart > 0.0 ? std::clamp(newStart / maxStart, 0.0, 1.0) : 0.0;
        invalidateColumns();
        update();
        notifyViewChanged();
    }

    void fitWidth() {
        zoom_ = 1.0;
        scroll_ = 0.0;
        invalidateColumns();
        update();
        notifyViewChanged();
    }

    void setScrollFraction(double fraction) {
        scroll_ = std::clamp(fraction, 0.0, 1.0);
        invalidateColumns();
        update();
    }

    double zoomFactor() const { return zoom_; }
    double scrollFraction() const { return scroll_; }
    double audioDuration() const { return hasAudio_ ? totalFrames() / sampleRate() : 0.0; }

    std::function<void(double, double)> onRegionPreview;
    std::function<void(double, double)> onRegionCommit;
    std::function<void()> onViewChanged;
    std::function<void(const std::vector<core::AudioEnvelopePoint>&, bool)> onEnvelopeChanged;
    std::function<void(const std::vector<core::AudioWarpMarker>&, double, double, bool)>
        onWarpEdit;
    std::function<void(const std::vector<float>&, bool)> onCuesChanged;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const int w = width();
        const int h = height();
        if (w <= 0 || h <= 1) return;
        p.fillRect(rect(), ui::themedColor("#0F1114"));

        if (!hasAudio_) {
            p.setRenderHint(QPainter::Antialiasing, true);
            const QRect box = rect().adjusted(18, 14, -18, -14);
            p.setPen(QPen(ui::themedColor("#2A3038"), 1.1, Qt::DashLine));
            p.setBrush(ui::themedColor("#14171B"));
            p.drawRoundedRect(box, 6, 6);
            QFont f = font();
            f.setPixelSize(11);
            f.setBold(!loading_);
            p.setFont(f);
            p.setPen(loading_ ? ui::themedColor("#80FFD2") : ui::themedColor("#8B95A1"));
            p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap,
                       message_.isEmpty() ? QStringLiteral("Select an audio clip") : message_);
            return;
        }

        // Ruler strip.
        p.fillRect(QRect(0, 0, w, kRulerHeight), ui::themedColor("#12151A"));
        p.setPen(ui::themedColor("#242A31"));
        p.drawLine(0, kRulerHeight - 1, w, kRulerHeight - 1);

        // Waveform columns (min/max envelope + RMS body).
        if (!columnsValid_ || cachedWidth_ != w || cachedStart_ != viewStartFrame() ||
            cachedEnd_ != viewStartFrame() + viewFrames()) {
            rebuildColumns();
        }
        const double total = totalFrames();
        const double sr = sampleRate();
        const double midY = kRulerHeight + (h - kRulerHeight) * 0.5;
        const double halfH = std::max(4.0, (h - kRulerHeight) * 0.5 - 8.0);
        if (columns_.empty()) {
            p.setPen(ui::themedColor("#5F6873"));
            p.drawText(rect().adjusted(0, kRulerHeight, 0, 0), Qt::AlignCenter,
                       QStringLiteral("No waveform data"));
        } else {
            const QColor envelope = ui::themedColor(QColor(0x80, 0xFF, 0xD2, 155));
            const QColor body = ui::themedColor(QColor(0x9B, 0xFF, 0xDF, 215));
            const int count = static_cast<int>(columns_.size());
            for (int i = 0; i < count; ++i) {
                const media::AudioPeakBucket& b = columns_[static_cast<size_t>(i)];
                const int x0 = static_cast<int>(std::floor(static_cast<double>(i) * w / count));
                const int x1 = std::max(x0 + 1, static_cast<int>(std::ceil(
                                                      static_cast<double>(i + 1) * w / count)));
                const double top = midY - static_cast<double>(b.max_value) * halfH;
                const double bottom = midY - static_cast<double>(b.min_value) * halfH;
                const int y0 = static_cast<int>(std::floor(std::min(top, bottom)));
                const int y1 = static_cast<int>(std::ceil(std::max(top, bottom)));
                p.fillRect(QRect(x0, y0, x1 - x0, std::max(1, y1 - y0)), envelope);
                const double rmsHalf = std::max(0.5, static_cast<double>(b.rms) * halfH);
                const int ry0 = static_cast<int>(std::floor(midY - rmsHalf));
                const int ry1 = static_cast<int>(std::ceil(midY + rmsHalf));
                p.fillRect(QRect(x0, ry0, x1 - x0, std::max(1, ry1 - ry0)), body);
            }
        }
        p.setPen(ui::themedColor(QColor(255, 255, 255, 18)));
        p.drawLine(0, static_cast<int>(midY), w, static_cast<int>(midY));

        // Beat ruler + grid. Sample modes derive beats from the project BPM; Warp mode
        // places beats through the marker map so stretched segments show their real grid.
        const bool warpMap = (mode_ == 1 || mode_ == 2 || mode_ == 3) && warpReady();
        double b0 = 0.0;
        double b1 = 0.0;
        if (warpMap) {
            b0 = warpBeatAtSource(viewStartFrame());
            b1 = warpBeatAtSource(viewStartFrame() + viewFrames());
            if (b1 < b0) std::swap(b0, b1);
        } else {
            b0 = viewStartFrame() / sr * bpm_ / 60.0;
            b1 = (viewStartFrame() + viewFrames()) / sr * bpm_ / 60.0;
        }
        const double step = gridStepBeats();
        const double firstBeat = std::floor(b0 / step) * step;
        QFont rulerFont = font();
        rulerFont.setPixelSize(9);
        p.setFont(rulerFont);
        for (double beat = firstBeat; beat <= b1 + step * 0.25; beat += step) {
            const double frame = warpMap ? warpSourceAtBeat(beat) : beat * 60.0 / bpm_ * sr;
            const double x = frameToX(frame);
            if (x < -1.0 || x > static_cast<double>(w) + 1.0) continue;
            const int xi = static_cast<int>(std::lround(x));
            p.setPen(ui::themedColor(QColor(255, 255, 255, 12)));
            p.drawLine(xi, kRulerHeight, xi, h);
            p.setPen(ui::themedColor(QColor(110, 120, 134)));
            p.drawLine(xi, kRulerHeight - 5, xi, kRulerHeight - 1);
            const QString label = (std::fabs(beat - std::round(beat)) < 1e-6)
                                      ? QString::number(static_cast<long long>(std::llround(beat)))
                                      : QString::number(beat, 'f', step < 0.5 ? 2 : 1);
            if (x + 4.0 < w - 18.0)
                p.drawText(QPointF(x + 4.0, kRulerHeight - 7.0), label);
        }
        if (total <= 0.0) return;

        // Dim the region outside the played window (sample trim for Sample mode, the
        // warped played window for Envelope/ADSR/Warp when warp geometry exists).
        double dimStart = regionStart_;
        double dimEnd = regionEnd_;
        if (mode_ != 0 && warpReady()) {
            const double totalBeats = warpTotalBeats();
            dimStart = warpSourceAtBeat(std::clamp(warpPlayStart_, 0.0, totalBeats));
            dimEnd = warpSourceAtBeat(warpPlayEndEffective());
            if (dimEnd < dimStart) std::swap(dimStart, dimEnd);
        }
        const double xIn = frameToX(dimStart);
        const double xOut = frameToX(dimEnd);
        const double clampedIn = std::clamp(xIn, 0.0, static_cast<double>(w));
        const double clampedOut = std::clamp(xOut, 0.0, static_cast<double>(w));
        if (clampedIn > 0.0)
            p.fillRect(QRectF(0.0, kRulerHeight, clampedIn, h - kRulerHeight),
                       ui::themedColor(QColor(7, 9, 12, 135)));
        if (clampedOut < w)
            p.fillRect(QRectF(clampedOut, kRulerHeight, w - clampedOut, h - kRulerHeight),
                       ui::themedColor(QColor(7, 9, 12, 135)));

        if (mode_ == 0) {
            const auto drawBracket = [&](double x, bool isStart) {
                if (x < -8.0 || x > static_cast<double>(w) + 8.0) return;
                const int xi = static_cast<int>(std::lround(x));
                const QColor accent(ui::themedColor("#80FFD2"));
                p.setPen(QPen(accent, 1.5));
                p.drawLine(xi, kRulerHeight + 1, xi, h - 1);
                p.setBrush(accent);
                p.setPen(QPen(ui::themedColor("#0E1416"), 1.0));
                QPainterPath path;
                if (isStart) {
                    path.moveTo(xi + 1.0, kRulerHeight + 2.0);
                    path.lineTo(xi + 9.0, kRulerHeight + 7.0);
                    path.lineTo(xi + 1.0, kRulerHeight + 12.0);
                } else {
                    path.moveTo(xi - 1.0, kRulerHeight + 2.0);
                    path.lineTo(xi - 9.0, kRulerHeight + 7.0);
                    path.lineTo(xi - 1.0, kRulerHeight + 12.0);
                }
                path.closeSubpath();
                p.drawPath(path);
            };
            drawBracket(xIn, true);
            drawBracket(xOut, false);
        } else if (mode_ == 1 && regionEnd_ > regionStart_) {
            // Clip-local envelope overlay (volume 0..1 or pan -1..+1).
            const double xa = beatToX(0.0);
            const double xb = beatToX(clipLengthBeats_);
            const int px0 = std::max(0, static_cast<int>(std::floor(std::min(xa, xb))));
            const int px1 = std::min(w - 1, static_cast<int>(std::ceil(std::max(xa, xb))));
            p.save();
            p.setClipRect(QRect(0, kRulerHeight + 1, w, h - kRulerHeight - 2));
            p.setRenderHint(QPainter::Antialiasing, true);
            const QColor envColor(ui::themedColor("#FFC857"));
            if (envelopePoints_.empty()) {
                p.setPen(QPen(ui::themedColor(QColor(255, 200, 87, 110)), 1.2, Qt::DashLine));
                const double baseY = envelopeYFromValue(envelopeTarget_ == 0 ? 1.0 : 0.0);
                p.drawLine(QPointF(px0, baseY), QPointF(px1, baseY));
            } else {
                QPainterPath curve;
                bool started = false;
                for (int x = px0; x <= px1; x += 2) {
                    const double beat = beatFromX(x);
                    const double value = core::audioEnvelopeValue(
                        envelopePoints_, beat, envelopeTarget_ == 0 ? 1.0f : 0.0f);
                    const QPointF pt(x, envelopeYFromValue(value));
                    if (!started) {
                        curve.moveTo(pt);
                        started = true;
                    } else {
                        curve.lineTo(pt);
                    }
                }
                p.setPen(QPen(envColor, 1.8));
                p.setBrush(Qt::NoBrush);
                p.drawPath(curve);
                for (size_t i = 0; i < envelopePoints_.size(); ++i) {
                    const core::AudioEnvelopePoint& point = envelopePoints_[i];
                    const double px = beatToX(point.beat);
                    const double py = envelopeYFromValue(point.value);
                    const bool hot = static_cast<int>(i) == envelopeDrag_;
                    p.setPen(QPen(ui::themedColor("#0E1416"), 1.2));
                    p.setBrush(hot ? ui::themedColor("#FFFFFF") : envColor);
                    p.drawEllipse(QPointF(px, py), hot ? 5.0 : 4.0, hot ? 5.0 : 4.0);
                }
            }
            p.restore();
        } else if (mode_ == 2 && regionEnd_ > regionStart_) {
            // ADSR amplitude shape over the played window.
            const double xa = beatToX(0.0);
            const double xb = beatToX(clipLengthBeats_);
            const int px0 = std::max(0, static_cast<int>(std::floor(std::min(xa, xb))));
            const int px1 = std::min(w - 1, static_cast<int>(std::ceil(std::max(xa, xb))));
            const double top = kRulerHeight + 10.0;
            const double bottom = h - 10.0;
            p.save();
            p.setClipRect(QRect(0, kRulerHeight + 1, w, h - kRulerHeight - 2));
            p.setRenderHint(QPainter::Antialiasing, true);
            QPainterPath curve;
            bool started = false;
            for (int x = px0; x <= px1; x += 2) {
                const double beat = beatFromX(x);
                const double gain = std::clamp(adsr_.gainAt(beat, clipLengthBeats_), 0.0, 1.0);
                const QPointF pt(x, bottom - gain * (bottom - top));
                if (!started) {
                    curve.moveTo(pt);
                    started = true;
                } else {
                    curve.lineTo(pt);
                }
            }
            p.setPen(QPen(ui::themedColor("#7FD8FF"), 1.8));
            p.setBrush(Qt::NoBrush);
            p.drawPath(curve);
            p.restore();
        } else if (mode_ == 3 && warpReady()) {
            // Warp strip: played window brackets + draggable marker flags with their beat.
            const double totalBeats = warpTotalBeats();
            const double xStart = frameToX(
                warpSourceAtBeat(std::clamp(warpPlayStart_, 0.0, totalBeats)));
            const double xEnd = frameToX(warpSourceAtBeat(warpPlayEndEffective()));
            const auto drawBracket = [&](double x, bool isStart) {
                if (x < -8.0 || x > static_cast<double>(w) + 8.0) return;
                const int xi = static_cast<int>(std::lround(x));
                const QColor accent(ui::themedColor("#80FFD2"));
                p.setPen(QPen(accent, 1.5));
                p.drawLine(xi, kRulerHeight + 1, xi, h - 1);
                p.setBrush(accent);
                p.setPen(QPen(ui::themedColor("#0E1416"), 1.0));
                QPainterPath path;
                if (isStart) {
                    path.moveTo(xi + 1.0, kRulerHeight + 2.0);
                    path.lineTo(xi + 9.0, kRulerHeight + 7.0);
                    path.lineTo(xi + 1.0, kRulerHeight + 12.0);
                } else {
                    path.moveTo(xi - 1.0, kRulerHeight + 2.0);
                    path.lineTo(xi - 9.0, kRulerHeight + 7.0);
                    path.lineTo(xi - 1.0, kRulerHeight + 12.0);
                }
                path.closeSubpath();
                p.drawPath(path);
            };
            drawBracket(xStart, true);
            drawBracket(xEnd, false);

            const QColor markerColor(ui::themedColor("#FFC857"));
            const bool dense = warpMarkers_.size() > 24;
            double lastLabelX = -1e9;
            for (size_t i = 0; i < warpMarkers_.size(); ++i) {
                const core::AudioWarpMarker& marker = warpMarkers_[i];
                const double x = frameToX(marker.source_frame);
                if (x < -8.0 || x > static_cast<double>(w) + 8.0) continue;
                const int xi = static_cast<int>(std::lround(x));
                const bool hot = warpDragKind_ == WarpDrag::Marker &&
                                 warpDragIndex_ == static_cast<int>(i);
                const QColor color = hot ? ui::themedColor("#FFFFFF") : markerColor;
                p.setPen(QPen(color, hot ? 2.0 : 1.5));
                p.drawLine(xi, kRulerHeight, xi, h);
                p.setBrush(color);
                p.setPen(QPen(ui::themedColor("#0E1416"), 1.0));
                QPainterPath flag;
                flag.moveTo(xi - 4.0, kRulerHeight - 10.0);
                flag.lineTo(xi + 4.0, kRulerHeight - 10.0);
                flag.lineTo(xi, kRulerHeight - 3.0);
                flag.closeSubpath();
                p.drawPath(flag);
                if (!dense && x - lastLabelX >= 30.0 && xi + 4 < w - 16) {
                    p.setPen(color);
                    QString label = QString::number(marker.beat, 'f', 2);
                    while (label.size() > 1 && label.endsWith('0')) label.chop(1);
                    if (label.endsWith('.')) label.chop(1);
                    p.drawText(QPointF(x + 4.0, h - 6.0), label);
                    lastLabelX = x;
                }
            }
        }

        // Clip cue markers (the same cue_points list as the Clip panel's Cue strip).
        // They are stored in source seconds, so zoom/scroll follows the source timeline.
        if (!cuePoints_.empty()) {
            const double sr = sampleRate();
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            QFont cueFont = font();
            cueFont.setPixelSize(9);
            cueFont.setBold(true);
            p.setFont(cueFont);
            const QColor cueColor = ui::themedColor("#FF9F0A");
            for (size_t i = 0; i < cuePoints_.size(); ++i) {
                const double seconds = static_cast<double>(cuePoints_[i]);
                if (!std::isfinite(seconds) || seconds < 0.0) continue;
                const double x = frameToX(seconds * sr);
                if (x < -8.0 || x > static_cast<double>(w) + 8.0) continue;
                const int xi = static_cast<int>(std::lround(x));
                p.setPen(QPen(cueColor, 1.4, Qt::DashLine));
                p.drawLine(xi, kRulerHeight + 1, xi, h - 1);
                const double cy = kRulerHeight + 8.0;
                QPolygonF diamond;
                diamond << QPointF(xi, cy - 4.5) << QPointF(xi + 4.5, cy)
                        << QPointF(xi, cy + 4.5) << QPointF(xi - 4.5, cy);
                p.setPen(QPen(ui::themedColor("#0E1416"), 1.0));
                p.setBrush(cueColor);
                p.drawPolygon(diamond);
                const QString label = QStringLiteral("C%1").arg(i + 1);
                const QRectF tag(xi + 5.0, kRulerHeight + 2.0, 22.0, 12.0);
                if (tag.right() < w) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(10, 12, 16, 170));
                    p.drawRoundedRect(tag, 2.0, 2.0);
                    p.setPen(cueColor);
                    p.drawText(tag.adjusted(3.0, 0.0, 0.0, 0.0),
                               Qt::AlignLeft | Qt::AlignVCenter, label);
                }
            }
            p.restore();
        }

        // Playhead line.
        if (playheadPlaying_ || playheadSeconds_ > 0.0005) {
            const double px = frameToX(playheadSeconds_ * sr);
            if (px >= -1.0 && px <= static_cast<double>(w) + 1.0) {
                const int x = static_cast<int>(std::lround(px));
                p.setPen(QPen(ui::themedColor("#FF6EC7"), 1.5));
                p.drawLine(x, 0, x, h);
                p.setBrush(ui::themedColor("#FF6EC7"));
                p.setPen(Qt::NoPen);
                QPainterPath tri;
                tri.moveTo(x - 4.0, 0.0);
                tri.lineTo(x + 4.0, 0.0);
                tri.lineTo(x, 6.0);
                tri.closeSubpath();
                p.drawPath(tri);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!hasAudio_) {
            QWidget::mousePressEvent(event);
            return;
        }
        // Middle-button drag pans the zoomed waveform left/right (content follows cursor).
        if (event->button() == Qt::MiddleButton) {
            if (canPan()) {
                panning_ = true;
                panStartX_ = event->position().x();
                panStartScroll_ = scroll_;
                setCursor(Qt::ClosedHandCursor);
            }
            event->accept();
            return;
        }
        // The ruler context menu is available in every editor mode. In Warp mode the
        // focused block below keeps warp-marker deletion first; for other modes (or when
        // warp is disabled) handle the ruler here.
        if (event->button() == Qt::RightButton &&
            event->position().y() <= kRulerHeight &&
            !(mode_ == 3 && warpReady())) {
            openCueMenu(event->position().x(), event->globalPosition().toPoint());
            event->accept();
            return;
        }
        // Grab a cue marker/tag with the left button and drag it horizontally.
        if (event->button() == Qt::LeftButton) {
            const int cueHit = hitCueHandle(event->position());
            if (cueHit >= 0) {
                cueDragIndex_ = cueHit;
                setCursor(Qt::SizeHorCursor);
                update();
                event->accept();
                return;
            }
        }
        if (mode_ == 3 && warpReady()) {
            const double x = event->position().x();
            const double y = event->position().y();
            if (event->button() == Qt::RightButton) {
                const int hit = hitWarpMarker(x);
                if (hit > 0 && hit + 1 < static_cast<int>(warpMarkers_.size())) {
                    warpMarkers_.erase(warpMarkers_.begin() + hit);
                    warpDragKind_ = WarpDrag::None;
                    warpDragIndex_ = -1;
                    update();
                    if (onWarpEdit)
                        onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, true);
                    event->accept();
                    return;
                }
                // Right-click on the Warp ruler opens the clip-cue menu. Interior warp
                // marker deletion above keeps its existing behaviour.
                if (y <= kRulerHeight + 2.0) {
                    openCueMenu(x, event->globalPosition().toPoint());
                    event->accept();
                    return;
                }
                QWidget::mousePressEvent(event);
                return;
            }
            if (event->button() == Qt::LeftButton) {
                const double totalBeats = warpTotalBeats();
                const double xStart = frameToX(
                    warpSourceAtBeat(std::clamp(warpPlayStart_, 0.0, totalBeats)));
                const double xEnd = frameToX(warpSourceAtBeat(warpPlayEndEffective()));
                if (std::fabs(x - xStart) <= 6.0) {
                    warpDragKind_ = WarpDrag::PlayStart;
                    setCursor(Qt::SizeHorCursor);
                    update();
                    event->accept();
                    return;
                }
                if (std::fabs(x - xEnd) <= 6.0) {
                    warpDragKind_ = WarpDrag::PlayEnd;
                    setCursor(Qt::SizeHorCursor);
                    update();
                    event->accept();
                    return;
                }
                int hit = hitWarpMarker(x);
                if (hit < 0 && y <= kRulerHeight + 8.0) {
                    // Click in the beat strip inserts a marker at the mapped beat; drag it
                    // away from the ruler to move its source anchor.
                    const double frame = std::clamp(xToFrame(x), 0.0, totalFrames());
                    core::AudioWarpMarker marker;
                    marker.source_frame = frame;
                    marker.beat = std::clamp(warpBeatAtSource(frame),
                                             warpMarkers_.front().beat,
                                             warpMarkers_.back().beat);
                    if (marker.beat > warpMarkers_.front().beat + 1e-4 &&
                        marker.beat < warpMarkers_.back().beat - 1e-4 &&
                        frame > warpMarkers_.front().source_frame + 1.0 &&
                        frame < warpMarkers_.back().source_frame - 1.0) {
                        auto it = std::lower_bound(
                            warpMarkers_.begin(), warpMarkers_.end(), frame,
                            [](const core::AudioWarpMarker& m, double f) {
                                return m.source_frame < f;
                            });
                        hit = static_cast<int>(it - warpMarkers_.begin());
                        warpMarkers_.insert(it, marker);
                        if (onWarpEdit)
                            onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, false);
                    }
                }
                if (hit >= 0 && hit < static_cast<int>(warpMarkers_.size())) {
                    warpDragKind_ = WarpDrag::Marker;
                    warpDragIndex_ = hit;
                    setCursor(Qt::SizeHorCursor);
                    update();
                    event->accept();
                    return;
                }
                QWidget::mousePressEvent(event);
                return;
            }
            QWidget::mousePressEvent(event);
            return;
        }
        if (mode_ == 1 && regionEnd_ > regionStart_) {
            if (event->button() == Qt::RightButton) {
                const int hit = hitEnvelopePoint(event->position());
                if (hit >= 0 && hit < static_cast<int>(envelopePoints_.size())) {
                    envelopePoints_.erase(envelopePoints_.begin() + hit);
                    envelopeDrag_ = -1;
                    update();
                    if (onEnvelopeChanged) onEnvelopeChanged(envelopePoints_, true);
                    event->accept();
                    return;
                }
            }
            if (event->button() == Qt::LeftButton) {
                const QPointF pos = event->position();
                if (pos.y() > kRulerHeight && pos.y() < height()) {
                    int hit = hitEnvelopePoint(pos);
                    if (hit < 0) {
                        core::AudioEnvelopePoint point;
                        point.beat = beatFromX(pos.x());
                        point.value = static_cast<float>(envelopeValueFromY(pos.y()));
                        point.curve = 0.0f;
                        auto it = std::lower_bound(
                            envelopePoints_.begin(), envelopePoints_.end(), point.beat,
                            [](const core::AudioEnvelopePoint& entry, double beat) {
                                return entry.beat < beat;
                            });
                        hit = static_cast<int>(it - envelopePoints_.begin());
                        envelopePoints_.insert(it, point);
                        if (onEnvelopeChanged) onEnvelopeChanged(envelopePoints_, false);
                    }
                    envelopeDrag_ = hit;
                    update();
                    event->accept();
                    return;
                }
            }
            QWidget::mousePressEvent(event);
            return;
        }
        if (event->button() != Qt::LeftButton || mode_ != 0) {
            QWidget::mousePressEvent(event);
            return;
        }
        const double x = event->position().x();
        const double inX = frameToX(regionStart_);
        const double outX = frameToX(regionEnd_);
        const double dIn = std::fabs(x - inX);
        const double dOut = std::fabs(x - outX);
        constexpr double kGrab = 7.0;
        if (dIn <= kGrab && dIn <= dOut) {
            dragMode_ = DragMode::In;
        } else if (dOut <= kGrab) {
            dragMode_ = DragMode::Out;
        } else {
            dragMode_ = DragMode::None;
        }
        if (dragMode_ != DragMode::None) {
            setCursor(Qt::SizeHorCursor);
            event->accept();
        } else {
            QWidget::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (panning_) {
            if (!(event->buttons() & Qt::MiddleButton)) {
                panning_ = false;
                setCursor(Qt::ArrowCursor);
                event->accept();
                return;
            }
            const double visible = viewFrames();
            const double total = totalFrames();
            const double maxStart = std::max(0.0, total - visible);
            if (maxStart > 0.0 && visible > 0.0) {
                const double framesPerPixel = visible / std::max(1, width());
                const double startAtPress =
                    maxStart * std::clamp(panStartScroll_, 0.0, 1.0);
                const double dx = event->position().x() - panStartX_;
                const double newStart = std::clamp(startAtPress - dx * framesPerPixel,
                                                   0.0, maxStart);
                scroll_ = maxStart > 0.0 ? std::clamp(newStart / maxStart, 0.0, 1.0)
                                         : 0.0;
                invalidateColumns();
                update();
                notifyViewChanged();
            }
            event->accept();
            return;
        }
        if (cueDragIndex_ >= 0 && cueDragIndex_ < static_cast<int>(cuePoints_.size())) {
            const double sr = sampleRate();
            const double total = std::max(0.0, totalFrames());
            const double maxSeconds = total / std::max(1.0, sr);
            double seconds = std::clamp(xToFrame(event->position().x()) / sr, 0.0, maxSeconds);
            const size_t index = static_cast<size_t>(cueDragIndex_);
            const double lower = index > 0 ? static_cast<double>(cuePoints_[index - 1]) : 0.0;
            const double upper = index + 1 < cuePoints_.size()
                                     ? static_cast<double>(cuePoints_[index + 1])
                                     : maxSeconds;
            if (upper - lower > 1e-6) {
                const double gap = std::min(0.02, (upper - lower) * 0.25);
                seconds = std::clamp(seconds, lower + gap, upper - gap);
            } else {
                seconds = static_cast<double>(cuePoints_[index]);
            }
            cuePoints_[index] = static_cast<float>(seconds);
            update();
            if (onCuesChanged) onCuesChanged(cuePoints_, false);
            event->accept();
            return;
        }
        if (mode_ == 3 && warpReady() && warpDragKind_ != WarpDrag::None) {
            const double totalBeats = warpTotalBeats();
            if (warpDragKind_ == WarpDrag::Marker && warpDragIndex_ >= 0 &&
                warpDragIndex_ < static_cast<int>(warpMarkers_.size())) {
                const double gap = 32.0;
                const double lo =
                    warpDragIndex_ > 0
                        ? warpMarkers_[static_cast<size_t>(warpDragIndex_ - 1)].source_frame + gap
                        : 0.0;
                const double hi =
                    warpDragIndex_ + 1 < static_cast<int>(warpMarkers_.size())
                        ? warpMarkers_[static_cast<size_t>(warpDragIndex_ + 1)].source_frame - gap
                        : totalFrames();
                const double frame = std::clamp(xToFrame(event->position().x()),
                                                std::min(lo, hi), std::max(lo, hi));
                warpMarkers_[static_cast<size_t>(warpDragIndex_)].source_frame =
                    std::clamp(frame, 0.0, totalFrames());
                update();
                if (onWarpEdit) onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, false);
                event->accept();
                return;
            }
            if (warpDragKind_ == WarpDrag::PlayStart || warpDragKind_ == WarpDrag::PlayEnd) {
                const double sourceFrame =
                    std::clamp(xToFrame(event->position().x()), 0.0, totalFrames());
                double beat = std::clamp(warpBeatAtSource(sourceFrame),
                                         warpMarkers_.front().beat,
                                         warpMarkers_.back().beat);
                // Warp loop brackets use the active BPM Snap grid: Auto snaps to the grid
                // lines currently visible in Warp mode (marker-mapped beats); fixed grids
                // snap to the chosen beat step. Start snaps to the grid, End snaps to whole
                // grid steps from Start so the loop length follows the displayed grid.
                const bool snap = snapEnabled_ && !event->modifiers().testFlag(Qt::AltModifier);
                const double snapStep = snap ? activeSnapBeats() : 0.0;
                if (warpDragKind_ == WarpDrag::PlayStart) {
                    const double end = warpPlayEndEffective();
                    if (snapStep > 1e-9) {
                        double startBeat = std::round(beat / snapStep) * snapStep;
                        const double maxStart =
                            std::max(0.0, std::floor((totalBeats - snapStep) / snapStep + 1e-9) *
                                              snapStep);
                        startBeat = std::clamp(startBeat, 0.0, maxStart);
                        if (startBeat >= end - 1e-9) {
                            startBeat = std::max(
                                0.0, std::floor((end - snapStep) / snapStep + 1e-9) * snapStep);
                        }
                        warpPlayStart_ = std::clamp(startBeat, 0.0,
                                                    std::max(0.0, totalBeats - 0.05));
                    } else {
                        warpPlayStart_ = std::clamp(beat, 0.0,
                                                    std::max(0.0, std::min(end - 0.05,
                                                                            totalBeats - 0.05)));
                    }
                } else {
                    const double start = std::clamp(warpPlayStart_, 0.0, totalBeats);
                    if (snapStep > 1e-9) {
                        double steps = std::max(1.0, std::round((beat - start) / snapStep));
                        const double maxSteps = std::floor((totalBeats - start) / snapStep + 1e-9);
                        if (maxSteps >= 1.0) {
                            steps = std::min(steps, maxSteps);
                        } else {
                            warpPlayEnd_ = std::clamp(beat, start + 0.05, totalBeats);
                            update();
                            if (onWarpEdit)
                                onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, false);
                            event->accept();
                            return;
                        }
                        warpPlayEnd_ = std::clamp(start + steps * snapStep, start + 0.05,
                                                  totalBeats);
                    } else {
                        warpPlayEnd_ = std::clamp(beat, start + 0.05, totalBeats);
                    }
                }
                update();
                if (onWarpEdit) onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, false);
                event->accept();
                return;
            }
        }
        if (mode_ == 1 && envelopeDrag_ >= 0 &&
            envelopeDrag_ < static_cast<int>(envelopePoints_.size())) {
            const QPointF pos = event->position();
            double beat = beatFromX(pos.x());
            const double lower =
                envelopeDrag_ > 0 ? envelopePoints_[static_cast<size_t>(envelopeDrag_ - 1)].beat + 1e-4
                                  : 0.0;
            const double upper =
                envelopeDrag_ + 1 < static_cast<int>(envelopePoints_.size())
                    ? envelopePoints_[static_cast<size_t>(envelopeDrag_ + 1)].beat - 1e-4
                    : clipLengthBeats_;
            beat = std::clamp(beat, std::min(lower, upper), std::max(lower, upper));
            auto& point = envelopePoints_[static_cast<size_t>(envelopeDrag_)];
            point.beat = beat;
            point.value = static_cast<float>(envelopeValueFromY(pos.y()));
            update();
            if (onEnvelopeChanged) onEnvelopeChanged(envelopePoints_, false);
            event->accept();
            return;
        }
        if (dragMode_ != DragMode::None) {
            const double total = totalFrames();
            double frame = xToFrame(event->position().x());
            const double gap = std::min(kMinRegionFrames, std::max(1.0, total));
            const double snapStep = activeSnapBeats();
            const bool snap = snapEnabled_ && snapStep > 1e-9 &&
                              !event->modifiers().testFlag(Qt::AltModifier);
            const double sr = std::max(1.0, sampleRate());
            const double gridFrames =
                snap ? std::max(1.0, snapStep * 60.0 / std::clamp(bpm_, 1.0, 400.0) * sr) : 0.0;
            if (dragMode_ == DragMode::In) {
                double next = std::clamp(frame, 0.0, std::max(0.0, regionEnd_ - gap));
                if (snap && gridFrames > 0.0)
                    next = std::clamp(std::round(next / gridFrames) * gridFrames, 0.0,
                                      std::max(0.0, regionEnd_ - gap));
                regionStart_ = next;
            } else {
                double next = std::clamp(frame, std::min(total, regionStart_ + gap), total);
                if (snap && gridFrames > 0.0) {
                    // Out snaps to whole beat-grid steps from In (loop length follows BPM).
                    const double minSteps = std::max(1.0, std::ceil(gap / gridFrames));
                    double steps = std::max(minSteps, std::round((next - regionStart_) / gridFrames));
                    while (steps > minSteps && regionStart_ + steps * gridFrames > total + 1e-6)
                        steps -= 1.0;
                    next = std::clamp(regionStart_ + steps * gridFrames,
                                      std::min(total, regionStart_ + gap), total);
                }
                regionEnd_ = next;
            }
            if (regionEnd_ < regionStart_) regionEnd_ = regionStart_;
            update();
            if (onRegionPreview) onRegionPreview(regionStart_, regionEnd_);
            event->accept();
            return;
        }
        if (hasAudio_) {
            const double x = event->position().x();
            if (hitCueHandle(event->position()) >= 0) {
                setCursor(Qt::SizeHorCursor);
            } else if (mode_ == 0) {
                const bool overIn = std::fabs(x - frameToX(regionStart_)) <= 7.0;
                const bool overOut = std::fabs(x - frameToX(regionEnd_)) <= 7.0;
                setCursor((overIn || overOut) ? Qt::SizeHorCursor : Qt::ArrowCursor);
            } else if (mode_ == 1) {
                setCursor(hitEnvelopePoint(event->position()) >= 0 ? Qt::SizeAllCursor
                                                                   : Qt::CrossCursor);
            } else if (mode_ == 3 && warpReady()) {
                const double totalBeats = warpTotalBeats();
                const double xStart = frameToX(
                    warpSourceAtBeat(std::clamp(warpPlayStart_, 0.0, totalBeats)));
                const double xEnd = frameToX(warpSourceAtBeat(warpPlayEndEffective()));
                const bool overBracket =
                    std::fabs(x - xStart) <= 6.0 || std::fabs(x - xEnd) <= 6.0;
                const bool overMarker = hitWarpMarker(x) >= 0;
                if (overBracket || overMarker)
                    setCursor(Qt::SizeHorCursor);
                else if (event->position().y() <= kRulerHeight + 8.0)
                    setCursor(Qt::CrossCursor);
                else
                    setCursor(Qt::ArrowCursor);
            } else {
                setCursor(Qt::ArrowCursor);
            }
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::MiddleButton && panning_) {
            panning_ = false;
            setCursor(mode_ == 1 ? Qt::CrossCursor : Qt::ArrowCursor);
            update();
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && cueDragIndex_ >= 0) {
            cueDragIndex_ = -1;
            setCursor(Qt::ArrowCursor);
            update();
            if (onCuesChanged) onCuesChanged(cuePoints_, true);
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && mode_ == 3 &&
            warpDragKind_ != WarpDrag::None) {
            warpDragKind_ = WarpDrag::None;
            warpDragIndex_ = -1;
            setCursor(Qt::ArrowCursor);
            update();
            if (onWarpEdit) onWarpEdit(warpMarkers_, warpPlayStart_, warpPlayEnd_, true);
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && mode_ == 1 && envelopeDrag_ >= 0) {
            envelopeDrag_ = -1;
            update();
            if (onEnvelopeChanged) onEnvelopeChanged(envelopePoints_, true);
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && dragMode_ != DragMode::None) {
            dragMode_ = DragMode::None;
            setCursor(Qt::ArrowCursor);
            update();
            if (onRegionCommit) onRegionCommit(regionStart_, regionEnd_);
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override {
        if (!hasAudio_) {
            QWidget::wheelEvent(event);
            return;
        }
        const QPoint delta = event->angleDelta();
        if (delta.isNull()) return;
        if (event->modifiers() & Qt::ShiftModifier) {
            const double step = static_cast<double>(delta.y()) / 120.0;
            setScrollFraction(scroll_ - step * 0.15);
            notifyViewChanged();
        } else {
            const double anchor =
                std::clamp(event->position().x() / std::max(1, width()), 0.0, 1.0);
            zoomBy(delta.y() > 0 ? 1.18 : 1.0 / 1.18, anchor);
        }
        event->accept();
    }

    void resizeEvent(QResizeEvent* event) override {
        invalidateColumns();
        QWidget::resizeEvent(event);
        notifyViewChanged();
    }

private:
    enum class DragMode { None, In, Out };
    enum class WarpDrag { None, Marker, PlayStart, PlayEnd };

    bool canPan() const {
        if (!hasAudio_) return false;
        const double total = totalFrames();
        const double visible = viewFrames();
        return total > 0.0 && visible > 0.0 && total > visible + 1e-6;
    }
    bool warpReady() const { return warpEnabled_ && warpMarkers_.size() >= 2; }
    double warpTotalBeats() const {
        if (warpMarkers_.size() >= 2) return warpMarkers_.back().beat;
        return std::max(0.0, warpBeats_);
    }
    double warpPlayEndEffective() const {
        const double total = warpTotalBeats();
        if (!(total > 0.0)) return 0.0;
        const double start = std::clamp(warpPlayStart_, 0.0, total);
        double end = warpPlayEnd_;
        if (!(end > start + 0.05) || end > total) end = total;
        return std::max(start, end);
    }
    double warpSourceAtBeat(double beat) const {
        return core::audioWarpBeatToSource(warpMarkers_, beat);
    }
    double warpBeatAtSource(double frame) const {
        return core::audioWarpSourceToBeat(warpMarkers_, frame);
    }
    int hitWarpMarker(double x) const {
        if (mode_ != 3 || !warpReady()) return -1;
        int best = -1;
        double bestDist = 6.5;
        for (size_t i = 0; i < warpMarkers_.size(); ++i) {
            const double bx = frameToX(warpMarkers_[i].source_frame);
            const double dist = std::fabs(x - bx);
            if (dist <= bestDist) {
                bestDist = dist;
                best = static_cast<int>(i);
            }
        }
        return best;
    }
    int hitCue(double x) const {
        if (cuePoints_.empty() || !hasAudio_) return -1;
        const double sr = sampleRate();
        int best = -1;
        double bestDist = 7.0;
        for (size_t i = 0; i < cuePoints_.size(); ++i) {
            const double seconds = static_cast<double>(cuePoints_[i]);
            if (!std::isfinite(seconds) || seconds < 0.0) continue;
            const double cx = frameToX(seconds * sr);
            const double dist = std::fabs(x - cx);
            if (dist <= bestDist) {
                bestDist = dist;
                best = static_cast<int>(i);
            }
        }
        return best;
    }
    /// Grab area around a cue's diamond + "Cn" tag, just below the ruler. Kept out of the
    /// waveform body so existing mode gestures (warp marker insert, envelope points) do not
    /// fight with dragging a cue.
    int hitCueHandle(const QPointF& pos) const {
        if (cuePoints_.empty() || !hasAudio_) return -1;
        if (pos.y() < kRulerHeight - 1.0 || pos.y() > kRulerHeight + 21.0) return -1;
        const double sr = sampleRate();
        int best = -1;
        double bestDist = 1e9;
        for (size_t i = 0; i < cuePoints_.size(); ++i) {
            const double seconds = static_cast<double>(cuePoints_[i]);
            if (!std::isfinite(seconds) || seconds < 0.0) continue;
            const double cx = frameToX(seconds * sr);
            if (pos.x() >= cx - 6.0 && pos.x() <= cx + 28.0) {
                const double dist = std::fabs(pos.x() - cx);
                if (dist < bestDist) {
                    bestDist = dist;
                    best = static_cast<int>(i);
                }
            }
        }
        return best;
    }
    void openCueMenu(double x, const QPoint& globalPos) {
        const double sr = sampleRate();
        const double total = std::max(0.0, totalFrames());
        const double clickFrame = std::clamp(xToFrame(x), 0.0, total);
        const double clickSeconds = clickFrame / sr;
        const double maxSeconds = total / std::max(1.0, sr);
        const int nearCue = hitCue(x);
        QMenu menu(this);
        QAction* removeAction = nullptr;
        QAction* addAction = nullptr;
        QAction* addPlayheadAction = nullptr;
        if (nearCue >= 0 && nearCue < static_cast<int>(cuePoints_.size())) {
            removeAction = menu.addAction(
                QStringLiteral("Remove Cue %1 (%2 s)")
                    .arg(nearCue + 1)
                    .arg(static_cast<double>(cuePoints_[static_cast<size_t>(nearCue)]), 0, 'f',
                         2));
        }
        if (cuePoints_.size() < kMaxClipCues) {
            if (nearCue < 0) {
                addAction = menu.addAction(
                    QStringLiteral("Add Cue at %1 s").arg(clickSeconds, 0, 'f', 2));
            }
            addPlayheadAction = menu.addAction(
                QStringLiteral("Add Cue at Playhead (%1 s)")
                    .arg(playheadSeconds_, 0, 'f', 2));
        } else {
            QAction* full = menu.addAction(
                QStringLiteral("Cue limit reached (%1)").arg(kMaxClipCues));
            full->setEnabled(false);
        }
        QAction* chosen = menu.exec(globalPos);
        auto appendCue = [this, maxSeconds](double seconds) {
            if (cuePoints_.size() >= kMaxClipCues) return;
            seconds = std::clamp(seconds, 0.0, maxSeconds);
            for (float cue : cuePoints_) {
                if (std::fabs(static_cast<double>(cue) - seconds) < kCueDedupeSeconds)
                    return;
            }
            cuePoints_.push_back(static_cast<float>(seconds));
            std::sort(cuePoints_.begin(), cuePoints_.end());
            update();
            if (onCuesChanged) onCuesChanged(cuePoints_, true);
        };
        if (chosen && chosen == removeAction && nearCue >= 0 &&
            nearCue < static_cast<int>(cuePoints_.size())) {
            cuePoints_.erase(cuePoints_.begin() + nearCue);
            update();
            if (onCuesChanged) onCuesChanged(cuePoints_, true);
        } else if (chosen && chosen == addAction) {
            appendCue(clickSeconds);
        } else if (chosen && chosen == addPlayheadAction) {
            appendCue(playheadSeconds_);
        }
    }

    double totalFrames() const { return hasAudio_ ? static_cast<double>(peaks_.frames) : 0.0; }
    double sampleRate() const { return peaks_.sampleRate > 0 ? peaks_.sampleRate : 48000.0; }
    double viewFrames() const {
        const double total = totalFrames();
        return total > 0.0 ? total / std::max(1.0, zoom_) : 0.0;
    }
    double viewStartFrame() const {
        const double total = totalFrames();
        const double visible = viewFrames();
        const double maxStart = std::max(0.0, total - visible);
        return maxStart * std::clamp(scroll_, 0.0, 1.0);
    }
    double frameToX(double frame) const {
        const double visible = viewFrames();
        if (!(visible > 0.0)) return 0.0;
        return (frame - viewStartFrame()) / visible * std::max(1, width());
    }
    double xToFrame(double x) const {
        const double visible = viewFrames();
        return viewStartFrame() + (x / std::max(1, width())) * visible;
    }
    void invalidateColumns() { columnsValid_ = false; }
    void notifyViewChanged() {
        if (onViewChanged) onViewChanged();
    }
    double beatToX(double beat) const {
        if (!(clipLengthBeats_ > 0.0)) return 0.0;
        if (warpReady()) {
            const double total = warpTotalBeats();
            const double start = std::clamp(warpPlayStart_, 0.0, total);
            const double end = warpPlayEndEffective();
            const double playLen = end - start;
            if (!(playLen > 0.0)) return 0.0;
            const double local = std::clamp(beat, 0.0, clipLengthBeats_);
            const double globalBeat =
                std::clamp(start + local * (playLen / clipLengthBeats_), start, end);
            return frameToX(warpSourceAtBeat(globalBeat));
        }
        if (!(regionEnd_ > regionStart_)) return 0.0;
        const double u = std::clamp(beat / clipLengthBeats_, 0.0, 1.0);
        return frameToX(regionStart_ + u * (regionEnd_ - regionStart_));
    }
    double beatFromX(double x) const {
        if (!(clipLengthBeats_ > 0.0)) return 0.0;
        if (warpReady()) {
            const double total = warpTotalBeats();
            const double start = std::clamp(warpPlayStart_, 0.0, total);
            const double end = warpPlayEndEffective();
            if (!(end > start)) return 0.0;
            const double frame = xToFrame(x);
            const double globalBeat =
                std::clamp(warpBeatAtSource(frame), start, end);
            return std::clamp((globalBeat - start) / (end - start) * clipLengthBeats_, 0.0,
                              clipLengthBeats_);
        }
        if (!(regionEnd_ > regionStart_)) return 0.0;
        const double frame = xToFrame(x);
        const double u = std::clamp((frame - regionStart_) / (regionEnd_ - regionStart_), 0.0, 1.0);
        return u * clipLengthBeats_;
    }
    double envelopeYFromValue(double value) const {
        const double top = kRulerHeight + 8.0;
        const double bottom = std::max(top + 1.0, height() - 8.0);
        if (envelopeTarget_ == 0) {
            const double v = std::clamp(value, 0.0, 1.0);
            return bottom - v * (bottom - top);
        }
        const double mid = (top + bottom) * 0.5;
        const double half = (bottom - top) * 0.5;
        return mid - std::clamp(value, -1.0, 1.0) * half;
    }
    double envelopeValueFromY(double y) const {
        const double top = kRulerHeight + 8.0;
        const double bottom = std::max(top + 1.0, height() - 8.0);
        if (envelopeTarget_ == 0)
            return std::clamp((bottom - y) / (bottom - top), 0.0, 1.0);
        const double mid = (top + bottom) * 0.5;
        const double half = (bottom - top) * 0.5;
        return std::clamp((mid - y) / half, -1.0, 1.0);
    }
    int hitEnvelopePoint(const QPointF& pos) const {
        if (mode_ != 1 || envelopePoints_.empty() || !hasAudio_) return -1;
        int best = -1;
        double bestDist = 9.0;
        for (size_t i = 0; i < envelopePoints_.size(); ++i) {
            const core::AudioEnvelopePoint& point = envelopePoints_[i];
            const double px = beatToX(point.beat);
            const double py = envelopeYFromValue(point.value);
            const double dist = std::hypot(pos.x() - px, pos.y() - py);
            if (dist <= bestDist) {
                bestDist = dist;
                best = static_cast<int>(i);
            }
        }
        return best;
    }
    void rebuildColumns() {
        cachedWidth_ = width();
        cachedStart_ = viewStartFrame();
        cachedEnd_ = cachedStart_ + viewFrames();
        columns_.clear();
        if (!hasAudio_ || !pcm_ || width() <= 0) {
            columnsValid_ = true;
            return;
        }
        const int64_t f0 = static_cast<int64_t>(std::floor(cachedStart_));
        const int64_t f1 = static_cast<int64_t>(std::ceil(cachedEnd_));
        const int buckets = std::clamp(width(), 1, 2048);
        columns_ = media::queryAudioPeaks(*pcm_, peaks_, f0, f1, buckets);
        columnsValid_ = true;
    }

    std::shared_ptr<const media::PcmClip> pcm_;
    media::AudioPeaks peaks_;
    bool hasAudio_ = false;
    bool loading_ = false;
    QString message_;
    double bpm_ = 120.0;
    double regionStart_ = 0.0;
    double regionEnd_ = 0.0;
    double playheadSeconds_ = 0.0;
    bool playheadPlaying_ = false;
    double zoom_ = 1.0;
    double scroll_ = 0.0;
    bool panning_ = false;
    double panStartX_ = 0.0;
    double panStartScroll_ = 0.0;
    int cueDragIndex_ = -1;
    int mode_ = 0;           // 0 Sample, 1 Envelope, 2 ADSR, 3 Warp
    int envelopeTarget_ = 0; // 0 Volume, 1 Pan
    int envelopeDrag_ = -1;
    double clipLengthBeats_ = 4.0;
    std::vector<core::AudioEnvelopePoint> envelopePoints_;
    core::AudioAdsr adsr_;
    // Warp display / drag state.
    bool warpEnabled_ = false;
    std::string warpMode_ = "stretch";
    double warpBpm_ = 120.0;
    double warpPlayStart_ = 0.0;
    double warpPlayEnd_ = 0.0;
    double warpBeats_ = 0.0;
    std::vector<core::AudioWarpMarker> warpMarkers_;
    std::vector<float> cuePoints_;
    WarpDrag warpDragKind_ = WarpDrag::None;
    int warpDragIndex_ = -1;
    DragMode dragMode_ = DragMode::None;
    bool snapEnabled_ = true;
    double snapBeats_ = 0.0; ///< 0 = Auto: follow the visible editor grid step
    std::vector<media::AudioPeakBucket> columns_;
    bool columnsValid_ = false;
    int cachedWidth_ = -1;
    double cachedStart_ = -1.0;
    double cachedEnd_ = -1.0;
};

// ============================================================================
// AudioClipPanel
// ============================================================================

AudioClipPanel::AudioClipPanel(QWidget* parent) : QWidget(parent) {
    ui::applyStoredStyle(this, QStringLiteral("AudioClipPanel{background:#0C0E11;}"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 5, 6, 6);
    root->setSpacing(4);

    // Header row: clip name, format/info, playhead, zoom controls.
    auto* header = new QHBoxLayout();
    header->setSpacing(6);
    nameLabel_ = new QLabel(QStringLiteral("Audio Clip"), this);
    ui::applyStoredStyle(nameLabel_, 
        QStringLiteral("color:#E6EAF0;font-size:12px;font-weight:700;"));
    infoLabel_ = new ElidedLabel(this);
    infoLabel_->setFullText(QStringLiteral("Select an audio clip"));
    ui::applyStoredStyle(infoLabel_, QStringLiteral("color:#8A94A2;font-size:10px;"));
    playheadLabel_ = new QLabel(QStringLiteral("0.00 s"), this);
    ui::applyStoredStyle(playheadLabel_, QStringLiteral("color:#80FFD2;font-size:10px;"));
    zoomOutBtn_ = new QPushButton(QStringLiteral("−"), this);
    zoomInBtn_ = new QPushButton(QStringLiteral("+"), this);
    zoomFitBtn_ = new QPushButton(QStringLiteral("Fit"), this);
    zoomLabel_ = new QLabel(QStringLiteral("100%"), this);
    zoomLabel_->setFixedWidth(38);
    zoomLabel_->setAlignment(Qt::AlignCenter);
    ui::applyStoredStyle(zoomLabel_, QStringLiteral("color:#9AA5B3;font-size:10px;"));
    for (QPushButton* button : {zoomOutBtn_, zoomInBtn_, zoomFitBtn_}) {
        button->setFixedHeight(20);
        ui::applyStoredStyle(button, sideButtonStyle());
        button->setFocusPolicy(Qt::NoFocus);
    }
    zoomOutBtn_->setToolTip(QStringLiteral("Zoom out (−)"));
    zoomInBtn_->setToolTip(QStringLiteral("Zoom in (+)"));
    zoomFitBtn_->setToolTip(QStringLiteral("Fit whole source"));
    auto makeModeButton = [this](const QString& text) {
        auto* button = new QPushButton(text, this);
        button->setCheckable(true);
        button->setFixedHeight(20);
        button->setFocusPolicy(Qt::NoFocus);
        ui::applyStoredStyle(button, QStringLiteral(
            "QPushButton{background:#15181C;border:1px solid #2C3138;color:#9AA5B3;"
            "border-radius:3px;padding:2px 7px;font-size:10px;}"
            "QPushButton:hover{color:#D8DEE8;border-color:#4A5563;}"
            "QPushButton:checked{background:#1A2628;border-color:#80FFD2;color:#80FFD2;font-weight:600;}"));
        return button;
    };
    modeSampleBtn_ = makeModeButton(QStringLiteral("Sample"));
    modeEnvelopeBtn_ = makeModeButton(QStringLiteral("Envelope"));
    modeAdsrBtn_ = makeModeButton(QStringLiteral("ADSR"));
    modeWarpBtn_ = makeModeButton(QStringLiteral("Warp"));
    modeSampleBtn_->setChecked(true);
    header->addWidget(nameLabel_);
    header->addWidget(infoLabel_);
    header->addSpacing(4);
    header->addWidget(modeSampleBtn_);
    header->addWidget(modeEnvelopeBtn_);
    header->addWidget(modeAdsrBtn_);
    header->addWidget(modeWarpBtn_);
    header->addSpacing(6);
    snapToggleBtn_ = makeModeButton(QStringLiteral("BPM Snap"));
    snapToggleBtn_->setObjectName(QStringLiteral("audioTrimBpmSnap"));
    snapToggleBtn_->setChecked(snapEnabled_);
    snapToggleBtn_->setToolTip(QStringLiteral(
        "Snap audio trim In/Out to the project BPM grid. Auto follows the grid lines visible "
        "in the editor ruler at the current zoom. Hold Alt while dragging to bypass."));
    snapGridCombo_ = new QComboBox(this);
    snapGridCombo_->setObjectName(QStringLiteral("audioTrimBpmGrid"));
    snapGridCombo_->addItem(QStringLiteral("Auto"), 0.0);
    snapGridCombo_->addItem(QStringLiteral("1/32 bt"), 0.03125);
    snapGridCombo_->addItem(QStringLiteral("1/16 bt"), 0.0625);
    snapGridCombo_->addItem(QStringLiteral("1/8 bt"), 0.125);
    snapGridCombo_->addItem(QStringLiteral("1/4 bt"), 0.25);
    snapGridCombo_->addItem(QStringLiteral("1/2 bt"), 0.5);
    snapGridCombo_->addItem(QStringLiteral("1 beat"), 1.0);
    snapGridCombo_->addItem(QStringLiteral("2 beats"), 2.0);
    snapGridCombo_->addItem(QStringLiteral("1 bar"), 4.0);
    {
        int best = 0;
        double bestDiff = 1e9;
        for (int i = 0; i < snapGridCombo_->count(); ++i) {
            const double diff = std::fabs(snapGridCombo_->itemData(i).toDouble() - snapBeats_);
            if (diff < bestDiff) {
                bestDiff = diff;
                best = i;
            }
        }
        snapGridCombo_->setCurrentIndex(best);
    }
    snapGridCombo_->setFixedHeight(20);
    snapGridCombo_->setToolTip(QStringLiteral(
        "BPM snap grid step for the audio editor trim/warp loop. Auto snaps to the grid "
        "currently visible in the editor ruler (follows zoom and scroll)."));
    ui::applyStoredStyle(snapGridCombo_, QStringLiteral(
        "QComboBox{background:#15181C;border:1px solid #2C3138;color:#D8DEE8;"
        "border-radius:3px;padding:1px 4px;font-size:10px;}"));
    snapGridCombo_->setEnabled(snapEnabled_);
    header->addWidget(snapToggleBtn_);
    header->addWidget(snapGridCombo_);
    header->addStretch(1);
    header->addWidget(playheadLabel_);
    header->addSpacing(6);
    header->addWidget(zoomOutBtn_);
    header->addWidget(zoomLabel_);
    header->addWidget(zoomInBtn_);
    header->addWidget(zoomFitBtn_);
    root->addWidget(wrapHorizontalToolRow(this, header));

    // Left controls rail + right waveform canvas live in a QSplitter so the rail/canvas
    // proportion is user-resizable; the dock panel itself can shrink freely.
    auto* bodySplitter = new QSplitter(Qt::Horizontal, this);
    bodySplitter->setChildrenCollapsible(false);
    bodySplitter->setHandleWidth(4);

    // Left controls rail: one page per editor mode.
    auto* rail = new QWidget(bodySplitter);
    rail->setMinimumWidth(110);
    auto* railLayout = new QVBoxLayout(rail);
    railLayout->setContentsMargins(0, 0, 0, 0);
    railLayout->setSpacing(4);
    const QString sectionStyle = QStringLiteral("color:#7F8B9A;font-size:9px;font-weight:700;");
    const QString smallStyle = QStringLiteral("color:#9AA5B3;font-size:10px;");
    auto addRailLabel = [&](QVBoxLayout* target, QWidget* parent, const QString& text,
                            bool section) {
        auto* label = new QLabel(text, parent);
        ui::applyStoredStyle(label, section ? sectionStyle : smallStyle);
        if (!section) label->setWordWrap(true);
        target->addWidget(label);
        return label;
    };
    auto addSpinRow = [&](QVBoxLayout* target, QWidget* parent, const QString& labelText,
                          QDoubleSpinBox*& spin, const QString& suffix, double minValue,
                          double maxValue, double step, int decimals = 3) {
        auto* row = new QHBoxLayout();
        row->setSpacing(4);
        auto* label = new QLabel(labelText, parent);
        label->setFixedWidth(48);
        ui::applyStoredStyle(label, smallStyle);
        spin = new QDoubleSpinBox(parent);
        spin->setDecimals(decimals);
        spin->setSingleStep(step);
        spin->setRange(minValue, maxValue);
        spin->setSuffix(suffix);
        spin->setFixedHeight(21);
        ui::applyStoredStyle(spin, spinStyle());
        spin->setKeyboardTracking(false);
        row->addWidget(label);
        row->addWidget(spin, 1);
        target->addLayout(row);
    };

    sidebarStack_ = new QStackedWidget(rail);
    sidebarStack_->setObjectName(QStringLiteral("audioClipSidebarStack"));
    auto* railScroll = new QScrollArea(rail);
    railScroll->setFrameShape(QFrame::NoFrame);
    railScroll->setWidgetResizable(true);
    railScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    railScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    railScroll->setWidget(sidebarStack_);
    railLayout->addWidget(railScroll, 1);

    // Page 0: Sample (trim + playback).
    auto* samplePage = new QWidget(sidebarStack_);
    auto* sampleLayout = new QVBoxLayout(samplePage);
    sampleLayout->setContentsMargins(0, 0, 0, 0);
    sampleLayout->setSpacing(4);
    addRailLabel(sampleLayout, samplePage, QStringLiteral("TRIM REGION"), true);
    addSpinRow(sampleLayout, samplePage, QStringLiteral("In"), inSpin_, QString(), 0.0, 0.0,
               0.01);
    addSpinRow(sampleLayout, samplePage, QStringLiteral("Out"), outSpin_, QString(), 0.0, 0.0,
               0.01);
    resetTrimBtn_ = new QPushButton(QStringLiteral("Reset Trim"), samplePage);
    resetTrimBtn_->setFixedHeight(20);
    ui::applyStoredStyle(resetTrimBtn_, sideButtonStyle());
    sampleLayout->addWidget(resetTrimBtn_);
    sampleLayout->addSpacing(4);

    addRailLabel(sampleLayout, samplePage, QStringLiteral("PLAYBACK"), true);
    auto* gainRow = new QHBoxLayout();
    gainRow->setSpacing(4);
    auto* gainLabel = new QLabel(QStringLiteral("Sample Gain"), samplePage);
    ui::applyStoredStyle(gainLabel, smallStyle);
    gainLabel->setToolTip(QStringLiteral(
        "Gain for this audio sample only; layer volume and MIDI instruments are unaffected"));
    gainValueLabel_ = new QLabel(QStringLiteral("0.0 dB"), samplePage);
    gainValueLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(gainValueLabel_, QStringLiteral("color:#D8DEE8;font-size:10px;"));
    gainRow->addWidget(gainLabel);
    gainRow->addStretch(1);
    gainRow->addWidget(gainValueLabel_);
    sampleLayout->addLayout(gainRow);
    gainSlider_ = new QSlider(Qt::Horizontal, samplePage);
    gainSlider_->setRange(-600, 120); // -60.0 .. +12.0 dB in 0.1 dB steps
    gainSlider_->setValue(0);
    gainSlider_->setToolTip(QStringLiteral(
        "Sample gain (dB): adjusts only this audio clip's sample playback"));
    ui::applyStoredStyle(gainSlider_, QStringLiteral(
        "QSlider::groove:horizontal{height:3px;background:#232830;border-radius:1px;}"
        "QSlider::handle:horizontal{width:9px;margin:-4px 0;border-radius:4px;background:#80FFD2;}"
        "QSlider::sub-page:horizontal{background:#3B8C7C;border-radius:1px;}"));
    sampleLayout->addWidget(gainSlider_);

    auto* pitchRow = new QHBoxLayout();
    pitchRow->setSpacing(4);
    auto* pitchLabel = new QLabel(QStringLiteral("Pitch"), samplePage);
    pitchLabel->setFixedWidth(42);
    ui::applyStoredStyle(pitchLabel, smallStyle);
    pitchSpin_ = new QDoubleSpinBox(samplePage);
    pitchSpin_->setRange(-24.0, 24.0);
    pitchSpin_->setDecimals(2);
    pitchSpin_->setSingleStep(1.0);
    pitchSpin_->setSuffix(QStringLiteral(" st"));
    pitchSpin_->setFixedHeight(21);
    pitchSpin_->setKeyboardTracking(false);
    ui::applyStoredStyle(pitchSpin_, spinStyle());
    pitchSpin_->setValue(0.0);
    pitchRow->addWidget(pitchLabel);
    pitchRow->addWidget(pitchSpin_, 1);
    sampleLayout->addLayout(pitchRow);

    reverseCheck_ = new QCheckBox(QStringLiteral("Reverse"), samplePage);
    ui::applyStoredStyle(reverseCheck_, QStringLiteral("QCheckBox{color:#C8D0DC;font-size:10px;}"));
    sampleLayout->addWidget(reverseCheck_);
    resetPlaybackBtn_ = new QPushButton(QStringLiteral("Reset Playback"), samplePage);
    resetPlaybackBtn_->setFixedHeight(20);
    ui::applyStoredStyle(resetPlaybackBtn_, sideButtonStyle());
    sampleLayout->addWidget(resetPlaybackBtn_);
    sampleLayout->addStretch(1);
    sidebarStack_->addWidget(samplePage);

    // Page 1: Envelope (volume/pan clip envelope).
    auto* envelopePage = new QWidget(sidebarStack_);
    auto* envelopeLayout = new QVBoxLayout(envelopePage);
    envelopeLayout->setContentsMargins(0, 0, 0, 0);
    envelopeLayout->setSpacing(4);
    addRailLabel(envelopeLayout, envelopePage, QStringLiteral("TARGET"), true);
    envelopeTargetCombo_ = new QComboBox(envelopePage);
    envelopeTargetCombo_->addItem(QStringLiteral("Volume (0..1)"));
    envelopeTargetCombo_->addItem(QStringLiteral("Pan (-1..+1)"));
    ui::applyStoredStyle(envelopeTargetCombo_, QStringLiteral(
        "QComboBox{background:#15181C;border:1px solid #2C3138;color:#D8DEE8;"
        "border-radius:3px;padding:1px 4px;font-size:10px;}"));
    envelopeLayout->addWidget(envelopeTargetCombo_);
    envelopeHint_ = addRailLabel(
        envelopeLayout, envelopePage,
        QStringLiteral("Click waveform to add a point, drag to shape it, right-click a point to "
                       "remove it. Envelope follows the trimmed clip in local beats."),
        false);
    clearEnvelopeBtn_ = new QPushButton(QStringLiteral("Clear Envelope"), envelopePage);
    clearEnvelopeBtn_->setFixedHeight(20);
    ui::applyStoredStyle(clearEnvelopeBtn_, sideButtonStyle());
    envelopeLayout->addWidget(clearEnvelopeBtn_);
    envelopeLayout->addStretch(1);
    sidebarStack_->addWidget(envelopePage);

    // Page 2: ADSR amplitude shape.
    auto* adsrPage = new QWidget(sidebarStack_);
    auto* adsrLayout = new QVBoxLayout(adsrPage);
    adsrLayout->setContentsMargins(0, 0, 0, 0);
    adsrLayout->setSpacing(4);
    addRailLabel(adsrLayout, adsrPage, QStringLiteral("AMPLITUDE SHAPE"), true);
    addSpinRow(adsrLayout, adsrPage, QStringLiteral("Attack"), attackSpin_,
               QStringLiteral(" b"), 0.0, 64.0, 0.05, 2);
    addSpinRow(adsrLayout, adsrPage, QStringLiteral("Decay"), decaySpin_, QStringLiteral(" b"),
               0.0, 64.0, 0.05, 2);
    addSpinRow(adsrLayout, adsrPage, QStringLiteral("Sustain"), sustainSpin_, QString(),
               0.0, 1.0, 0.01, 2);
    addSpinRow(adsrLayout, adsrPage, QStringLiteral("Release"), releaseSpin_,
               QStringLiteral(" b"), 0.0, 64.0, 0.05, 2);
    addRailLabel(adsrLayout, adsrPage,
                 QStringLiteral("0 delay pair = identity; attack/decay/release are clip-local "
                                "beats. Sustain 1.0 = full level."),
                 false);
    resetAdsrBtn_ = new QPushButton(QStringLiteral("Reset ADSR"), adsrPage);
    resetAdsrBtn_->setFixedHeight(20);
    ui::applyStoredStyle(resetAdsrBtn_, sideButtonStyle());
    adsrLayout->addWidget(resetAdsrBtn_);
    adsrLayout->addStretch(1);
    sidebarStack_->addWidget(adsrPage);

    // Page 3: Warp markers, tempo detection and warped loop window.
    auto* warpPage = new QWidget(sidebarStack_);
    auto* warpLayout = new QVBoxLayout(warpPage);
    warpLayout->setContentsMargins(0, 0, 0, 0);
    warpLayout->setSpacing(3);
    addRailLabel(warpLayout, warpPage, QStringLiteral("WARP"), true);
    warpEnableCheck_ = new QCheckBox(QStringLiteral("Enable Warp"), warpPage);
    ui::applyStoredStyle(warpEnableCheck_, QStringLiteral("QCheckBox{color:#C8D0DC;font-size:10px;}"));
    warpEnableCheck_->setToolTip(QStringLiteral(
        "Route this clip through the warp cache: markers map source frames onto beats and "
        "playback follows the project tempo."));
    warpLayout->addWidget(warpEnableCheck_);
    warpModeCombo_ = new QComboBox(warpPage);
    warpModeCombo_->addItem(QStringLiteral("Stretch (pitch lock)"));
    warpModeCombo_->addItem(QStringLiteral("Re-pitch (varispeed)"));
    warpModeCombo_->setToolTip(QStringLiteral(
        "Warp mode: Stretch keeps pitch while stretching; Re-pitch lets pitch follow speed."));
    ui::applyStoredStyle(warpModeCombo_, QStringLiteral(
        "QComboBox{background:#15181C;border:1px solid #2C3138;color:#D8DEE8;"
        "border-radius:3px;padding:1px 4px;font-size:9px;}"));
    warpLayout->addWidget(warpModeCombo_);
    addSpinRow(warpLayout, warpPage, QStringLiteral("Tempo"), warpBpmSpin_,
               QStringLiteral(" BPM"), 20.0, 400.0, 0.5, 2);
    warpBpmSpin_->setToolTip(QStringLiteral(
        "Clip's own tempo. Changing it scales marker beats and the played window."));
    auto* detectRow = new QHBoxLayout();
    detectRow->setSpacing(3);
    detectTempoBtn_ = new QPushButton(QStringLiteral("Detect Tempo"), warpPage);
    transientsBtn_ = new QPushButton(QStringLiteral("To Transients"), warpPage);
    detectTempoBtn_->setToolTip(QStringLiteral(
        "Analyse the trimmed region in the background, set its tempo and anchor markers."));
    transientsBtn_->setToolTip(QStringLiteral(
        "Detect transients and pin grid-snapped markers on each hit (detects tempo first "
        "when warp has no markers yet)."));
    for (QPushButton* button : {detectTempoBtn_, transientsBtn_}) {
        button->setFixedHeight(20);
        ui::applyStoredStyle(button, sideButtonStyle());
        button->setFocusPolicy(Qt::NoFocus);
        detectRow->addWidget(button);
    }
    warpLayout->addLayout(detectRow);
    {
        auto* loopRow = new QHBoxLayout();
        loopRow->setSpacing(4);
        auto* loopLabel = new QLabel(QStringLiteral("Loop"), warpPage);
        ui::applyStoredStyle(loopLabel, QStringLiteral("color:#8892A0;font-size:9px;"));
        loopLabel->setFixedWidth(34);
        warpLoopCombo_ = new QComboBox(warpPage);
        warpLoopCombo_->setObjectName(QStringLiteral("warpLoopCycle"));
        warpLoopCombo_->addItem(QStringLiteral("Whole window"), 0.0);
        warpLoopCombo_->addItem(QStringLiteral("1/4 bar \u00b7 1 beat"), 1.0);
        warpLoopCombo_->addItem(QStringLiteral("1/2 bar \u00b7 2 beat"), 2.0);
        warpLoopCombo_->addItem(QStringLiteral("1 bar \u00b7 4 beat"), 4.0);
        warpLoopCombo_->addItem(QStringLiteral("2 bar \u00b7 8 beat"), 8.0);
        warpLoopCombo_->addItem(QStringLiteral("4 bar \u00b7 16 beat"), 16.0);
        warpLoopCombo_->addItem(QStringLiteral("8 bar \u00b7 32 beat"), 32.0);
        warpLoopCombo_->setToolTip(QStringLiteral(
            "Loop cycle in bars (4/4). The loop starts on a whole beat and always wraps on "
            "the project beat grid; 1 bar = 4 beats."));
        ui::applyStoredStyle(warpLoopCombo_, QStringLiteral(
            "QComboBox{background:#15181C;border:1px solid #2C3138;color:#D8DEE8;"
            "border-radius:3px;padding:1px 4px;font-size:9px;}"));
        loopRow->addWidget(loopLabel);
        loopRow->addWidget(warpLoopCombo_, 1);
        warpLayout->addLayout(loopRow);
    }
    addSpinRow(warpLayout, warpPage, QStringLiteral("Start"), warpStartSpin_,
               QStringLiteral(" b"), 0.0, 0.0, 1.0, 2);
    addSpinRow(warpLayout, warpPage, QStringLiteral("End"), warpEndSpin_,
               QStringLiteral(" b"), 0.0, 0.0, 1.0, 2);
    warpStartSpin_->setToolTip(QStringLiteral(
        "Warped loop start in beats; snapped to a whole beat so the loop stays on beat."));
    warpEndSpin_->setToolTip(QStringLiteral(
        "Warped loop end in beats (whole beats from Start; follows the Loop cycle)."));
    resetWarpWindowBtn_ = new QPushButton(QStringLiteral("Reset Window"), warpPage);
    resetWarpWindowBtn_->setFixedHeight(20);
    ui::applyStoredStyle(resetWarpWindowBtn_, sideButtonStyle());
    resetWarpWindowBtn_->setFocusPolicy(Qt::NoFocus);
    resetWarpWindowBtn_->setToolTip(QStringLiteral("Play the whole warp again."));
    warpLayout->addWidget(resetWarpWindowBtn_);
    warpInfoLabel_ = addRailLabel(
        warpLayout, warpPage,
        QStringLiteral("Deteksi tempo / BPM membuat marker. Klik strip atas untuk tambah "
                       "marker, drag flag, klik kanan hapus; bracket cyan trim loop."),
        false);
    ui::applyStoredStyle(warpInfoLabel_, QStringLiteral("color:#7D8896;font-size:9px;"));
    warpLayout->addStretch(1);
    sidebarStack_->addWidget(warpPage);

    statusLabel_ = new QLabel(QStringLiteral("No audio clip selected"), rail);
    statusLabel_->setWordWrap(true);
    ui::applyStoredStyle(statusLabel_, QStringLiteral("color:#7D8896;font-size:9px;"));
    railLayout->addWidget(statusLabel_);
    bodySplitter->addWidget(rail);

    // Canvas + horizontal scrollbar.
    auto* canvasHost = new QWidget(bodySplitter);
    auto* canvasCol = new QVBoxLayout(canvasHost);
    canvasCol->setContentsMargins(0, 0, 0, 0);
    canvasCol->setSpacing(2);
    canvas_ = new AudioWaveformCanvas(canvasHost);
    canvas_->setSnapGrid(snapBeats_, snapEnabled_);
    canvasCol->addWidget(canvas_, 1);
    hScroll_ = new QScrollBar(Qt::Horizontal, canvasHost);
    hScroll_->setRange(0, 1000);
    hScroll_->setPageStep(250);
    hScroll_->setFixedHeight(11);
    hScroll_->setVisible(false);
    canvasCol->addWidget(hScroll_);
    bodySplitter->addWidget(canvasHost);
    bodySplitter->setStretchFactor(0, 0);
    bodySplitter->setStretchFactor(1, 1);
    bodySplitter->setSizes({158, 800});
    root->addWidget(bodySplitter, 1);

    canvas_->onRegionPreview = [this](double startFrame, double endFrame) {
        regionStartFrame_ = startFrame;
        regionEndFrame_ = endFrame;
        hasRegionEdit_ = true;
        syncRegionControls();
        applyRegionEdit(false);
    };
    canvas_->onRegionCommit = [this](double startFrame, double endFrame) {
        regionStartFrame_ = startFrame;
        regionEndFrame_ = endFrame;
        hasRegionEdit_ = true;
        syncRegionControls();
        applyRegionEdit(true);
    };
    canvas_->onViewChanged = [this] {
        const bool zoomed = canvas_->zoomFactor() > 1.001;
        hScroll_->setVisible(zoomed);
        if (zoomed) {
            const QSignalBlocker block(hScroll_);
            hScroll_->setValue(static_cast<int>(std::lround(canvas_->scrollFraction() * 1000.0)));
        }
        zoomLabel_->setText(QStringLiteral("%1%").arg(
            static_cast<int>(std::lround(canvas_->zoomFactor() * 100.0))));
        zoomOutBtn_->setEnabled(canvas_->zoomFactor() > 1.001);
        zoomInBtn_->setEnabled(canvas_->zoomFactor() < 63.99);
        zoomFitBtn_->setEnabled(canvas_->zoomFactor() > 1.001);
    };
    connect(hScroll_, &QScrollBar::valueChanged, this, [this](int value) {
        canvas_->setScrollFraction(static_cast<double>(value) / 1000.0);
    });
    connect(zoomOutBtn_, &QPushButton::clicked, this, [this] { canvas_->zoomBy(1.0 / 1.35, 0.5); });
    connect(zoomInBtn_, &QPushButton::clicked, this, [this] { canvas_->zoomBy(1.35, 0.5); });
    connect(zoomFitBtn_, &QPushButton::clicked, this, [this] { canvas_->fitWidth(); });
    connect(snapToggleBtn_, &QPushButton::toggled, this, [this](bool on) {
        snapEnabled_ = on;
        if (snapGridCombo_) snapGridCombo_->setEnabled(on);
        if (canvas_) canvas_->setSnapGrid(snapBeats_, snapEnabled_);
    });
    connect(snapGridCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                snapBeats_ = snapGridCombo_->currentData().toDouble();
                if (canvas_) canvas_->setSnapGrid(snapBeats_, snapEnabled_);
                    });

    connect(inSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        if (syncingControls_ || !peaks_.valid()) return;
        const double sr = sampleRate();
        const double total = totalFrames();
        double frame = std::clamp(value * sr, 0.0,
                                  std::max(0.0, regionEndFrame_ - kMinRegionFrames));
        const double snapStep =
            snapBeats_ > 1e-9 ? snapBeats_ : (canvas_ ? canvas_->gridStepBeats() : 1.0);
        if (snapEnabled_ && snapStep > 1e-9) {
            const double bpm = std::clamp(ctx_.projectBpm > 0.0 ? ctx_.projectBpm : 120.0, 1.0, 400.0);
            const double grid = std::max(1.0, snapStep * 60.0 / bpm * sr);
            frame = std::clamp(std::round(frame / grid) * grid, 0.0,
                               std::max(0.0, regionEndFrame_ - kMinRegionFrames));
        }
        regionStartFrame_ = frame;
        if (regionEndFrame_ < regionStartFrame_ + kMinRegionFrames)
            regionEndFrame_ = std::min(total, regionStartFrame_ + kMinRegionFrames);
        hasRegionEdit_ = true;
        canvas_->setRegionFrames(regionStartFrame_, regionEndFrame_);
        syncRegionControls();
        applyRegionEdit(false);
    });
    connect(outSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        if (syncingControls_ || !peaks_.valid()) return;
        const double sr = sampleRate();
        const double total = totalFrames();
        double frame = std::clamp(value * sr,
                                  std::min(total, regionStartFrame_ + kMinRegionFrames),
                                  total);
        const double snapStep =
            snapBeats_ > 1e-9 ? snapBeats_ : (canvas_ ? canvas_->gridStepBeats() : 1.0);
        if (snapEnabled_ && snapStep > 1e-9) {
            const double bpm = std::clamp(ctx_.projectBpm > 0.0 ? ctx_.projectBpm : 120.0, 1.0, 400.0);
            const double grid = std::max(1.0, snapStep * 60.0 / bpm * sr);
            const double minSteps = std::max(1.0, std::ceil(kMinRegionFrames / grid));
            double steps = std::max(minSteps, std::round((frame - regionStartFrame_) / grid));
            while (steps > minSteps && regionStartFrame_ + steps * grid > total + 1e-6)
                steps -= 1.0;
            frame = std::clamp(regionStartFrame_ + steps * grid,
                               std::min(total, regionStartFrame_ + kMinRegionFrames), total);
        }
        regionEndFrame_ = std::max(regionStartFrame_ + kMinRegionFrames, frame);
        regionEndFrame_ = std::min(regionEndFrame_, total);
        hasRegionEdit_ = true;
        canvas_->setRegionFrames(regionStartFrame_, regionEndFrame_);
        syncRegionControls();
        applyRegionEdit(false);
    });
    connect(inSpin_, &QDoubleSpinBox::editingFinished, this, [this] {
        if (peaks_.valid() && hasRegionEdit_) applyRegionEdit(true);
    });
    connect(outSpin_, &QDoubleSpinBox::editingFinished, this, [this] {
        if (peaks_.valid() && hasRegionEdit_) applyRegionEdit(true);
    });
    connect(resetTrimBtn_, &QPushButton::clicked, this, [this] { applyResetTrim(); });

    connect(gainSlider_, &QSlider::valueChanged, this, [this](int value) {
        if (syncingControls_) return;
        const float db = static_cast<float>(value) / 10.0f;
        ctx_.clip.sample_gain_db = db;
        gainValueLabel_->setText(QStringLiteral("%1 dB").arg(db, 0, 'f', 1));
        emitCurrentEdit(false, true, false, false, false);
    });
    connect(gainSlider_, &QSlider::sliderReleased, this, [this] {
        emitCurrentEdit(false, true, false, false, true);
    });
    connect(pitchSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double semitones) {
                if (syncingControls_) return;
                const float ratio = std::clamp(
                    static_cast<float>(std::pow(2.0, semitones / 12.0)), 0.25f, 4.0f);
                ctx_.clip.pitch = ratio;
                emitCurrentEdit(false, false, true, false, false);
            });
    connect(pitchSpin_, &QDoubleSpinBox::editingFinished, this, [this] {
        emitCurrentEdit(false, false, true, false, true);
    });
    connect(reverseCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncingControls_) return;
        ctx_.clip.direction = on ? 1 : 0;
        emitCurrentEdit(false, false, false, true, true);
    });
    connect(resetPlaybackBtn_, &QPushButton::clicked, this, [this] {
        if (!ctx_.hasClip || !ctx_.isAudioClip) return;
        ctx_.clip.sample_gain_db = 0.0f;
        ctx_.clip.pitch = 1.0f;
        ctx_.clip.direction = 0;
        syncPlaybackControls();
        emitCurrentEdit(false, true, true, true, true);
    });

    connect(modeSampleBtn_, &QPushButton::clicked, this, [this] { setMode(0); });
    connect(modeEnvelopeBtn_, &QPushButton::clicked, this, [this] { setMode(1); });
    connect(modeAdsrBtn_, &QPushButton::clicked, this, [this] { setMode(2); });
    connect(modeWarpBtn_, &QPushButton::clicked, this, [this] { setMode(3); });

    canvas_->onEnvelopeChanged = [this](const std::vector<core::AudioEnvelopePoint>& points,
                                        bool commit) {
        onCanvasEnvelope(points, commit);
    };
    canvas_->onWarpEdit = [this](const std::vector<core::AudioWarpMarker>& markers,
                                 double playStart, double playEnd, bool commit) {
        onCanvasWarp(markers, playStart, playEnd, commit);
    };
    canvas_->onCuesChanged = [this](const std::vector<float>& cues, bool commit) {
        onCanvasCues(cues, commit);
    };

    connect(envelopeTargetCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                envelopeTarget_ = std::clamp(index, 0, 1);
                if (canvas_) canvas_->setEnvelopeTarget(envelopeTarget_);
                syncEnvelopeControls();
            });
    connect(clearEnvelopeBtn_, &QPushButton::clicked, this, [this] { clearEnvelope(); });

    auto wireAdsr = [this](QDoubleSpinBox* spin) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) {
                    if (syncingControls_) return;
                    applyAdsrEdit(false);
                });
        connect(spin, &QDoubleSpinBox::editingFinished, this, [this] {
            if (!syncingControls_) applyAdsrEdit(true);
        });
    };
    for (QDoubleSpinBox* spin : {attackSpin_, decaySpin_, sustainSpin_, releaseSpin_})
        wireAdsr(spin);
    connect(resetAdsrBtn_, &QPushButton::clicked, this, [this] { applyResetAdsr(); });

    connect(warpEnableCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncingControls_) return;
        applyWarpToggle(on);
    });
    connect(warpModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (syncingControls_) return;
                applyWarpMode(index);
            });
    auto wireWarpSpin = [this](QDoubleSpinBox* spin, bool bpm) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, bpm](double) {
                    if (syncingControls_) return;
                    if (bpm) applyWarpBpm(false);
                    else applyWarpWindow(false);
                });
        connect(spin, &QDoubleSpinBox::editingFinished, this, [this, bpm] {
            if (syncingControls_) return;
            if (bpm) applyWarpBpm(true);
            else applyWarpWindow(true);
        });
    };
    wireWarpSpin(warpBpmSpin_, true);
    wireWarpSpin(warpStartSpin_, false);
    wireWarpSpin(warpEndSpin_, false);
    connect(detectTempoBtn_, &QPushButton::clicked, this, [this] {
        pendingTransientPin_ = false;
        requestAnalysis(0);
    });
    connect(transientsBtn_, &QPushButton::clicked, this, [this] {
        if (!peaks_.valid() || !pcm_) return;
        if (ctx_.clip.audio_edit.warp_markers.size() >= 2) {
            pendingTransientPin_ = false;
            requestAnalysis(1);
        } else {
            pendingTransientPin_ = true;
            requestAnalysis(0);
        }
    });
    connect(resetWarpWindowBtn_, &QPushButton::clicked, this, [this] { resetWarpWindow(); });
    connect(warpLoopCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                if (syncingControls_) return;
                applyWarpLoop();
            });

    syncModeUi();
    setControlsEnabled(false);
}

AudioClipPanel::~AudioClipPanel() {
    {
        std::lock_guard<std::mutex> lock(loaderMutex_);
        loaderQuit_ = true;
        loaderLatestGeneration_ = ++loaderNextGeneration_;
    }
    loaderCv_.notify_all();
    if (loaderThread_.joinable()) loaderThread_.join();
}

void AudioClipPanel::startLoader() {
    if (loaderThread_.joinable()) return;
    loaderThread_ = std::thread([this] { loaderLoop(); });
}

void AudioClipPanel::loaderLoop() {
    for (;;) {
        std::string path;
        uint64_t generation = 0;
        std::optional<AnalysisRequest> analysis;
        {
            std::unique_lock<std::mutex> lock(loaderMutex_);
            loaderCv_.wait(lock, [this] {
                return loaderQuit_ || !loaderPendingPath_.empty() ||
                       loaderPendingAnalysis_.has_value();
            });
            if (loaderQuit_) return;
            if (!loaderPendingPath_.empty()) {
                path = std::move(loaderPendingPath_);
                loaderPendingPath_.clear();
                generation = loaderPendingGeneration_;
            } else if (loaderPendingAnalysis_) {
                analysis = std::move(loaderPendingAnalysis_);
                loaderPendingAnalysis_.reset();
            } else {
                continue;
            }
        }

        if (!analysis) {
            LoadResult result;
            result.generation = generation;
            result.path = path;
            const std::string cacheDir = rona::Paths::cacheDir().toStdString();
            std::string reason;
            const std::string cache = media::decodeAudioCache(path, cacheDir, &reason);
            bool stale = false;
            {
                std::lock_guard<std::mutex> lock(loaderMutex_);
                stale = loaderQuit_ || loaderLatestGeneration_ != generation;
            }
            if (!stale) {
                if (!cache.empty()) {
                    auto pcm = media::PcmClip::open(cache);
                    if (pcm) {
                        {
                            std::lock_guard<std::mutex> lock(loaderMutex_);
                            stale = loaderQuit_ || loaderLatestGeneration_ != generation;
                        }
                        if (!stale) {
                            result.pcm = pcm;
                            result.peaks = media::buildAudioPeaks(*pcm);
                            if (!result.peaks.valid()) result.error = "No audio data";
                        }
                    } else {
                        result.error = "Cannot open decoded audio cache";
                    }
                } else {
                    result.error = reason.empty() ? "No audio track" : reason;
                }
            }
            if (stale) continue;
            {
                std::lock_guard<std::mutex> lock(loaderMutex_);
                if (loaderQuit_ || loaderLatestGeneration_ != generation) continue;
                loaderResult_ = std::move(result);
            }
            QMetaObject::invokeMethod(
                this, [this] { consumeLoadResult(); }, Qt::QueuedConnection);
            continue;
        }

        AnalysisResult result;
        result.generation = analysis->generation;
        result.kind = analysis->kind;
        if (!analysis->pcm) {
            result.error = "No audio data";
        } else if (analysis->kind == 0) {
            result.bpm = media::detectTempo(*analysis->pcm, analysis->offsetFrames,
                                            analysis->lengthFrames, analysis->sampleRate);
        } else {
            result.transients = media::detectTransients(
                *analysis->pcm, analysis->offsetFrames, analysis->lengthFrames,
                analysis->sampleRate, 128);
        }
        {
            std::lock_guard<std::mutex> lock(loaderMutex_);
            if (loaderQuit_ || loaderLatestGeneration_ != analysis->generation) continue;
            loaderAnalysisResult_ = std::move(result);
        }
        QMetaObject::invokeMethod(
            this, [this] { consumeAnalysisResult(); }, Qt::QueuedConnection);
    }
}

void AudioClipPanel::requestPeaks(const std::string& path) {
    {
        std::lock_guard<std::mutex> lock(loaderMutex_);
        loaderLatestGeneration_ = ++loaderNextGeneration_;
        currentLoadGeneration_ = loaderLatestGeneration_;
        loaderPendingPath_ = path;
        loaderPendingGeneration_ = loaderLatestGeneration_;
    }
    startLoader();
    loaderCv_.notify_one();
}

void AudioClipPanel::consumeLoadResult() {
    LoadResult result;
    bool haveResult = false;
    {
        std::lock_guard<std::mutex> lock(loaderMutex_);
        if (loaderResult_) {
            result = std::move(*loaderResult_);
            loaderResult_.reset();
            haveResult = true;
        }
    }
    if (!haveResult) return;
    if (result.generation != currentLoadGeneration_ || result.path != ctx_.mediaPath) return;
    peaksLoading_ = false;
    if (result.pcm && result.peaks.valid()) {
        pcm_ = std::move(result.pcm);
        peaks_ = result.peaks;
        peaksError_.clear();
        canvas_->setPeaks(pcm_, peaks_);
        canvas_->setProjectBpm(ctx_.projectBpm);
        reloadRegionFromContext();
        syncRegionControls();
        syncEnvelopeControls();
        syncAdsrControls();
        syncWarpControls();
        pushEditVisuals();
        syncPlaybackControls();
        setControlsEnabled(true);
        updateInfoLabels();
        canvas_->fitWidth();
    } else {
        pcm_.reset();
        peaks_ = media::AudioPeaks{};
        peaksError_ = result.error.empty() ? "No audio track" : result.error;
        const QString message = QStringLiteral("No waveform: %1").arg(
            QString::fromStdString(peaksError_));
        canvas_->setError(message);
        setControlsEnabled(false);
        updateInfoLabels();
    }
}

void AudioClipPanel::setContext(const Context& ctx) {
    const uint64_t oldId = ctx_.clipId;
    const std::string oldPath = ctx_.mediaPath;
    const bool oldHas = ctx_.hasClip;
    const bool oldAudio = ctx_.isAudioClip;
    ctx_ = ctx;
    const bool selectionChanged =
        ctx_.clipId != oldId || ctx_.mediaPath != oldPath || ctx_.hasClip != oldHas ||
        ctx_.isAudioClip != oldAudio;

    if (!ctx_.hasClip || !ctx_.isAudioClip || ctx_.mediaPath.empty()) {
        {
            std::lock_guard<std::mutex> lock(loaderMutex_);
            loaderLatestGeneration_ = ++loaderNextGeneration_;
            currentLoadGeneration_ = loaderLatestGeneration_;
            loaderPendingPath_.clear();
            loaderPendingAnalysis_.reset();
            loaderAnalysisResult_.reset();
        }
        peaksPath_.clear();
        analysisBusy_ = false;
        analysisKind_ = 0;
        pendingTransientPin_ = false;
        warpStatusMessage_.clear();
        peaksLoading_ = false;
        peaksError_.clear();
        pcm_.reset();
        peaks_ = media::AudioPeaks{};
        regionStartFrame_ = regionEndFrame_ = 0.0;
        hasRegionEdit_ = false;
        canvas_->clearAudio(ctx_.hasClip ? QStringLiteral("This clip has no audio waveform")
                                         : QStringLiteral("Select an audio clip"),
                            false);
        canvas_->setRegionFrames(0.0, 0.0);
        setControlsEnabled(false);
        syncRegionControls();
        syncPlaybackControls();
        syncEnvelopeControls();
        syncAdsrControls();
        syncWarpControls();
        pushEditVisuals();
        updateInfoLabels();
        zoomLabel_->setText(QStringLiteral("100%"));
        hScroll_->setVisible(false);
        return;
    }

    const bool needLoad = peaksPath_ != ctx_.mediaPath ||
                          (!peaks_.valid() && !peaksLoading_ && peaksError_.empty());
    if (needLoad) {
        peaksPath_ = ctx_.mediaPath;
        peaksLoading_ = true;
        peaksError_.clear();
        pcm_.reset();
        peaks_ = media::AudioPeaks{};
        hasRegionEdit_ = false;
        regionStartFrame_ = regionEndFrame_ = 0.0;
        analysisBusy_ = false;
        analysisKind_ = 0;
        pendingTransientPin_ = false;
        warpStatusMessage_.clear();
        {
            std::lock_guard<std::mutex> lock(loaderMutex_);
            loaderPendingAnalysis_.reset();
            loaderAnalysisResult_.reset();
        }
        setControlsEnabled(false);
        canvas_->clearAudio(
            QStringLiteral("Loading waveform…\n%1")
                .arg(QString::fromStdString(QFileInfo(QString::fromStdString(ctx_.mediaPath))
                                                .fileName()
                                                .toStdString())),
            true);
        requestPeaks(ctx_.mediaPath);
    } else if (peaks_.valid()) {
        if (selectionChanged) {
            hasRegionEdit_ = false;
            analysisBusy_ = false;
            analysisKind_ = 0;
            pendingTransientPin_ = false;
            warpStatusMessage_.clear();
            std::lock_guard<std::mutex> lock(loaderMutex_);
            loaderLatestGeneration_ = ++loaderNextGeneration_;
            currentLoadGeneration_ = loaderLatestGeneration_;
            loaderPendingAnalysis_.reset();
            loaderAnalysisResult_.reset();
        }
        if (selectionChanged) {
            canvas_->setPeaks(pcm_, peaks_);
        }
        canvas_->setProjectBpm(ctx_.projectBpm);
        if (!canvas_->dragging()) {
            reloadRegionFromContext();
            syncRegionControls();
            canvas_->setRegionFrames(regionStartFrame_, regionEndFrame_);
        }
        if (selectionChanged) canvas_->fitWidth();
        syncEnvelopeControls();
        syncAdsrControls();
        syncWarpControls();
        syncPlaybackControls();
        setControlsEnabled(true);
    } else {
        setControlsEnabled(false);
        syncEnvelopeControls();
        syncAdsrControls();
        syncWarpControls();
    }
    pushEditVisuals();
    syncPlaybackControls();
    updateInfoLabels();
}

double AudioClipPanel::visibleGridBeats() const {
    if (canvas_) {
        const double grid = canvas_->gridStepBeats();
        if (grid > 1e-9) return grid;
    }
    return 1.0;
}

double AudioClipPanel::effectiveSnapBeats() const {
    return snapBeats_ > 1e-9 ? snapBeats_ : visibleGridBeats();
}

void AudioClipPanel::setTrimSnap(bool enabled, double beats) {
    const double nextBeats = beats > 0.0 ? beats : 0.0;
    if (std::fabs(snapBeats_ - nextBeats) > 1e-9) snapBeats_ = nextBeats;
    snapEnabled_ = enabled;
    if (snapToggleBtn_) {
        const QSignalBlocker block(snapToggleBtn_);
        snapToggleBtn_->setChecked(snapEnabled_);
    }
    if (snapGridCombo_) {
        const QSignalBlocker block(snapGridCombo_);
        int best = 0;
        double bestDiff = 1e9;
        for (int i = 0; i < snapGridCombo_->count(); ++i) {
            const double diff = std::fabs(snapGridCombo_->itemData(i).toDouble() - snapBeats_);
            if (diff < bestDiff) {
                bestDiff = diff;
                best = i;
            }
        }
        snapGridCombo_->setCurrentIndex(best);
        snapGridCombo_->setEnabled(snapEnabled_);
    }
    if (canvas_) canvas_->setSnapGrid(snapBeats_, snapEnabled_);
}

void AudioClipPanel::setPlayhead(double seconds, bool playing) {
    lastPlayheadSeconds_ = std::max(0.0, seconds);
    lastPlayheadPlaying_ = playing;
    double canvasSeconds = lastPlayheadSeconds_;
    const core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    if (edit.warp_enabled && edit.warp_markers.size() >= 2) {
        // Engine playhead is in warped cache seconds; the waveform is drawn in source
        // frames, so map cache time -> clip beat -> source frame.
        const double total = edit.warp_markers.back().beat;
        const double start = std::clamp(edit.warp_play_start, 0.0, total);
        const double end = core::audioWarpPlayEnd(edit);
        const double bpm = std::clamp(ctx_.projectBpm, 1.0, 400.0);
        const double beat = std::clamp(start + lastPlayheadSeconds_ * bpm / 60.0, start, end);
        const double frame = core::audioWarpBeatToSource(edit.warp_markers, beat);
        canvasSeconds = frame / std::max(1.0, sampleRate());
    }
    canvas_->setPlayhead(canvasSeconds, lastPlayheadPlaying_);
    if (peaks_.valid() || ctx_.hasClip) {
        const double duration = peaks_.valid() ? peaks_.frames / sampleRate()
                                                : std::max(0.0, ctx_.mediaDuration);
        const QString text = QStringLiteral("%1 / %2")
                                 .arg(canvasSeconds, 0, 'f', 2)
                                 .arg(duration, 0, 'f', 2);
        if (playheadLabel_->text() != text) playheadLabel_->setText(text);
    }
}

double AudioClipPanel::totalFrames() const {
    if (peaks_.valid()) return static_cast<double>(peaks_.frames);
    const auto& edit = ctx_.clip.audio_edit;
    if (edit.source_frames > 0) return static_cast<double>(edit.source_frames);
    return std::max(0.0, ctx_.mediaDuration * 48000.0);
}

double AudioClipPanel::sampleRate() const {
    if (peaks_.sampleRate > 0) return static_cast<double>(peaks_.sampleRate);
    if (ctx_.clip.audio_edit.source_sample_rate > 0.0)
        return ctx_.clip.audio_edit.source_sample_rate;
    return 48000.0;
}

void AudioClipPanel::reloadRegionFromContext() {
    const double total = totalFrames();
    const double sr = sampleRate();
    if (!(total > 0.0)) {
        regionStartFrame_ = regionEndFrame_ = 0.0;
        return;
    }
    const auto& clip = ctx_.clip;
    const auto& edit = clip.audio_edit;
    const double durationSeconds = total / sr;
    // The legacy seconds trim is the live playback field during Tahap 2 (the panel keeps
    // it in sync whenever the frame bracket changes and the Clip panel can still edit it).
    // A future-only frame region is accepted as a fallback when no legacy trim is set.
    const bool legacyTrim = clip.in_point >= 0.0f || clip.out_point > 0.0f;
    const bool frameRegion = edit.source_frames > 0 && edit.source_length_frames > 0 &&
                             (edit.source_offset_frames > 0.0 ||
                              edit.source_length_frames < edit.source_frames);
    if (legacyTrim || !frameRegion) {
        const double inSeconds = clip.in_point >= 0.0f ? static_cast<double>(clip.in_point) : 0.0;
        const double outSeconds = clip.out_point > 0.0f
                                      ? static_cast<double>(clip.out_point)
                                      : durationSeconds;
        regionStartFrame_ = std::clamp(inSeconds * sr, 0.0, total);
        regionEndFrame_ = std::clamp(outSeconds * sr, regionStartFrame_, total);
    } else {
        regionStartFrame_ = std::clamp(edit.source_offset_frames, 0.0, total);
        const double length =
            std::max(1.0, static_cast<double>(edit.source_length_frames));
        regionEndFrame_ = std::clamp(regionStartFrame_ + length, regionStartFrame_, total);
    }
    if (regionEndFrame_ <= regionStartFrame_)
        regionEndFrame_ = std::min(total, regionStartFrame_ + std::min(kMinRegionFrames, total));
    if (regionEndFrame_ < regionStartFrame_) regionEndFrame_ = regionStartFrame_;
    // The sample trim is the single trim source of truth: refresh source frames and keep
    // the warped played window mapped onto the same source range.
    core::ClipAudioEdit& ctxEdit = ctx_.clip.audio_edit;
    ctxEdit.source_sample_rate = sr;
    if (ctxEdit.source_frames <= 0)
        ctxEdit.source_frames = static_cast<int64_t>(std::llround(total));
    ctxEdit.source_offset_frames = regionStartFrame_;
    ctxEdit.source_length_frames = std::max<int64_t>(
        1, static_cast<int64_t>(std::llround(regionEndFrame_ - regionStartFrame_)));
    if (ctxEdit.warp_markers.size() >= 2) {
        core::audioWarpSyncWindowToTrim(ctxEdit);
        ctxEdit.clip_length_beats = core::audioWarpPlayLen(ctxEdit);
    }
}

void AudioClipPanel::syncRegionControls() {
    syncingControls_ = true;
    const double sr = sampleRate();
    const double duration = totalFrames() / std::max(1.0, sr);
    const bool canTrim = peaks_.valid();
    if (canTrim) {
        inSpin_->setRange(0.0, duration);
        outSpin_->setRange(0.0, duration);
        inSpin_->setValue(regionStartFrame_ / sr);
        outSpin_->setValue(regionEndFrame_ / sr);
    } else {
        inSpin_->setRange(0.99, 1.0); // keep disabled-looking but harmless
        inSpin_->setValue(1.0);
        outSpin_->setRange(0.99, 1.0);
        outSpin_->setValue(1.0);
    }
    inSpin_->setEnabled(canTrim);
    outSpin_->setEnabled(canTrim);
    resetTrimBtn_->setEnabled(canTrim);
    syncingControls_ = false;
}

void AudioClipPanel::syncPlaybackControls() {
    syncingControls_ = true;
    const int gainValue = std::clamp(static_cast<int>(std::lround(ctx_.clip.sample_gain_db * 10.0f)),
                                     gainSlider_->minimum(), gainSlider_->maximum());
    gainSlider_->setValue(gainValue);
    gainValueLabel_->setText(
        QStringLiteral("%1 dB").arg(static_cast<double>(gainValue) / 10.0, 0, 'f', 1));
    const double pitch = std::clamp(static_cast<double>(ctx_.clip.pitch), 0.25, 4.0);
    const double semitones = 12.0 * std::log2(pitch);
    pitchSpin_->setValue(semitones);
    reverseCheck_->setChecked(ctx_.clip.direction == 1);
    syncingControls_ = false;
}

void AudioClipPanel::updateInfoLabels() {
    const QString fallbackName = QStringLiteral("Audio Clip");
    if (!ctx_.hasClip) {
        nameLabel_->setText(fallbackName);
        infoLabel_->setFullText(QStringLiteral("Select an audio clip"));
        statusLabel_->setText(QStringLiteral("No audio clip selected"));
        playheadLabel_->setText(QStringLiteral("0.00 s"));
        return;
    }
    const QString clipName = !ctx_.clipName.empty()
                                 ? QString::fromStdString(ctx_.clipName)
                                 : QFileInfo(QString::fromStdString(ctx_.mediaPath)).fileName();
    nameLabel_->setText(clipName.isEmpty() ? fallbackName : clipName);
    const QString fileName = QFileInfo(QString::fromStdString(ctx_.mediaPath)).fileName();
    if (peaks_.valid()) {
        const double seconds = static_cast<double>(peaks_.frames) / sampleRate();
        infoLabel_->setFullText(QStringLiteral("%1 · 48 kHz stereo · %2")
                                .arg(fileName, formatSeconds(seconds)));
        statusLabel_->setText(QStringLiteral("BPM %1 · frame/beat editor")
                                  .arg(ctx_.projectBpm, 0, 'f', 1));
        playheadLabel_->setText(QStringLiteral("%1 / %2")
                                    .arg(lastPlayheadSeconds_, 0, 'f', 2)
                                    .arg(seconds, 0, 'f', 2));
    } else if (peaksLoading_) {
        infoLabel_->setFullText(fileName.isEmpty() ? QStringLiteral("Loading…") : fileName);
        statusLabel_->setText(QStringLiteral("Loading waveform…"));
    } else if (!peaksError_.empty()) {
        infoLabel_->setFullText(fileName.isEmpty() ? QStringLiteral("Audio") : fileName);
        statusLabel_->setText(QString::fromStdString(peaksError_));
    } else if (!ctx_.isAudioClip) {
        infoLabel_->setFullText(QStringLiteral("Not an audio clip"));
        statusLabel_->setText(QStringLiteral("Select an audio/media clip with audio"));
    } else {
        infoLabel_->setFullText(fileName);
        statusLabel_->setText(QStringLiteral("Preparing waveform…"));
    }
}

void AudioClipPanel::setControlsEnabled(bool enabled) {
    const bool hasAudioClip = ctx_.hasClip && ctx_.isAudioClip && !ctx_.mediaPath.empty();
    const bool canTrim = enabled && peaks_.valid();
    inSpin_->setEnabled(canTrim);
    outSpin_->setEnabled(canTrim);
    resetTrimBtn_->setEnabled(canTrim);
    gainSlider_->setEnabled(hasAudioClip);
    pitchSpin_->setEnabled(hasAudioClip);
    reverseCheck_->setEnabled(hasAudioClip);
    resetPlaybackBtn_->setEnabled(hasAudioClip);
    modeSampleBtn_->setEnabled(hasAudioClip);
    modeEnvelopeBtn_->setEnabled(canTrim);
    modeAdsrBtn_->setEnabled(canTrim);
    envelopeTargetCombo_->setEnabled(canTrim);
    clearEnvelopeBtn_->setEnabled(canTrim && !envelopeForTarget().empty());
    attackSpin_->setEnabled(canTrim);
    decaySpin_->setEnabled(canTrim);
    sustainSpin_->setEnabled(canTrim);
    releaseSpin_->setEnabled(canTrim);
    resetAdsrBtn_->setEnabled(canTrim);
    modeWarpBtn_->setEnabled(hasAudioClip);
    if (warpEnableCheck_) warpEnableCheck_->setEnabled(canTrim);
    if (warpModeCombo_) warpModeCombo_->setEnabled(canTrim);
    if (warpBpmSpin_) warpBpmSpin_->setEnabled(canTrim);
    if (detectTempoBtn_) detectTempoBtn_->setEnabled(canTrim && !analysisBusy_);
    if (transientsBtn_) transientsBtn_->setEnabled(canTrim && !analysisBusy_);
    const bool canWarpWindow =
        canTrim && ctx_.clip.audio_edit.warp_markers.size() >= 2;
    if (warpLoopCombo_) warpLoopCombo_->setEnabled(canWarpWindow);
    if (warpStartSpin_) warpStartSpin_->setEnabled(canWarpWindow);
    if (warpEndSpin_) warpEndSpin_->setEnabled(canWarpWindow);
    if (resetWarpWindowBtn_) resetWarpWindowBtn_->setEnabled(canWarpWindow);
    zoomOutBtn_->setEnabled(enabled && peaks_.valid() && canvas_->zoomFactor() > 1.001);
    zoomInBtn_->setEnabled(enabled && peaks_.valid() && canvas_->zoomFactor() < 63.99);
    zoomFitBtn_->setEnabled(enabled && peaks_.valid() && canvas_->zoomFactor() > 1.001);
}

void AudioClipPanel::fillRegionFields(core::ClipAudioEdit& edit) const {
    const double sr = sampleRate();
    edit.source_sample_rate = sr;
    const int64_t total = peaks_.valid() ? peaks_.frames
                                         : (edit.source_frames > 0
                                                ? edit.source_frames
                                                : static_cast<int64_t>(totalFrames()));
    if (total > 0) edit.source_frames = total;
    const double maxFrame = static_cast<double>(std::max<int64_t>(0, edit.source_frames));
    const double start = maxFrame > 0.0
                             ? std::clamp(regionStartFrame_, 0.0, maxFrame)
                             : std::max(0.0, regionStartFrame_);
    double end = maxFrame > 0.0 ? std::clamp(regionEndFrame_, start, maxFrame)
                                : std::max(start + 1.0, regionEndFrame_);
    if (!(end > start)) end = start + 1.0;
    edit.source_offset_frames = start;
    edit.source_length_frames =
        std::max<int64_t>(1, static_cast<int64_t>(std::llround(end - start)));
    if (edit.warp_markers.size() >= 2) {
        core::audioWarpSyncWindowToTrim(edit);
        if (edit.warp_loop_beats > 0.0) {
            // Explicit warp loop: snap the start/length to the active BPM Snap grid and
            // write the exact frames back to the sample trim.
            const double snapStep = snapEnabled_ ? effectiveSnapBeats() : 1.0;
            if (core::audioWarpQuantizeLoopToBeats(edit, snapStep))
                core::audioWarpSyncTrimToWindow(edit);
        }
        edit.clip_length_beats = core::audioWarpPlayLen(edit);
    } else {
        edit.clip_length_beats = (static_cast<double>(edit.source_length_frames) / sr) *
                                 std::clamp(ctx_.projectBpm, 1.0, 400.0) / 60.0;
    }
}

void AudioClipPanel::emitCurrentEdit(bool audio, bool sampleGain, bool pitch, bool direction,
                                     bool commitUndo, bool regionChanged) {
    if (!ctx_.hasClip || ctx_.clipId == 0 || !ctx_.isAudioClip) return;
    Edit edit;
    if (audio) {
        core::ClipAudioEdit updated = ctx_.clip.audio_edit;
        if (!regionChanged && updated.warp_markers.size() >= 2 &&
            updated.warp_loop_beats > 0.0) {
            // Envelope / ADSR / cue edits do not touch the trim; keep the explicit warp
            // loop window (including fractional Auto-snap lengths) exactly as-is.
            const double sr = sampleRate();
            updated.source_sample_rate = sr;
            const int64_t total =
                peaks_.valid()
                    ? peaks_.frames
                    : (updated.source_frames > 0
                           ? updated.source_frames
                           : static_cast<int64_t>(std::llround(totalFrames())));
            if (total > 0) updated.source_frames = total;
            updated.clip_length_beats = core::audioWarpPlayLen(updated);
        } else {
            fillRegionFields(updated);
        }
        core::normalizeClipAudioEdit(updated);
        ctx_.clip.audio_edit = updated;
        edit.audioEdit = updated;
        edit.updateAudioEdit = true;
        pushEditVisuals();
    }
    if (sampleGain) {
        edit.sampleGainDb = ctx_.clip.sample_gain_db;
        edit.updateSampleGain = true;
    }
    if (pitch) {
        edit.pitch = ctx_.clip.pitch;
        edit.updatePitch = true;
    }
    if (direction) {
        edit.direction = ctx_.clip.direction;
        edit.updateDirection = true;
    }
    if (onEdit) onEdit(ctx_.clipId, edit, commitUndo);
}

void AudioClipPanel::applyRegionEdit(bool commitUndo) {
    emitCurrentEdit(true, false, false, false, commitUndo, true);
}

void AudioClipPanel::applySampleGainEdit(bool commitUndo) {
    emitCurrentEdit(false, true, false, false, commitUndo);
}

void AudioClipPanel::applyPitchEdit(bool commitUndo) {
    emitCurrentEdit(false, false, true, false, commitUndo);
}

void AudioClipPanel::applyDirectionEdit(bool commitUndo) {
    emitCurrentEdit(false, false, false, true, commitUndo);
}

void AudioClipPanel::applyResetTrim() {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    regionStartFrame_ = 0.0;
    regionEndFrame_ = static_cast<double>(peaks_.frames);
    hasRegionEdit_ = true;
    canvas_->setRegionFrames(regionStartFrame_, regionEndFrame_);
    syncRegionControls();
    applyRegionEdit(true);
}

double AudioClipPanel::clipLengthBeats() const {
    const auto& edit = ctx_.clip.audio_edit;
    if (edit.warp_enabled && edit.warp_markers.size() >= 2) {
        const double played = core::audioWarpPlayLen(edit);
        if (played > 0.0) return played;
    }
    if (edit.clip_length_beats > 0.0) return edit.clip_length_beats;
    const double sr = std::max(1.0, sampleRate());
    const double frames = regionEndFrame_ > regionStartFrame_
                              ? regionEndFrame_ - regionStartFrame_
                              : totalFrames();
    const double seconds = frames / sr;
    return std::max(0.25, seconds * std::clamp(ctx_.projectBpm, 1.0, 400.0) / 60.0);
}

std::vector<core::AudioEnvelopePoint>& AudioClipPanel::envelopeForTarget() {
    auto& edit = ctx_.clip.audio_edit;
    return envelopeTarget_ == 0 ? edit.volume_envelope : edit.pan_envelope;
}

const std::vector<core::AudioEnvelopePoint>& AudioClipPanel::envelopeForTarget() const {
    const auto& edit = ctx_.clip.audio_edit;
    return envelopeTarget_ == 0 ? edit.volume_envelope : edit.pan_envelope;
}

void AudioClipPanel::syncModeUi() {
    if (!canvas_ || !sidebarStack_) return;
    mode_ = std::clamp(mode_, 0, 3);
    const QSignalBlocker b0(modeSampleBtn_);
    const QSignalBlocker b1(modeEnvelopeBtn_);
    const QSignalBlocker b2(modeAdsrBtn_);
    const QSignalBlocker b3(modeWarpBtn_);
    modeSampleBtn_->setChecked(mode_ == 0);
    modeEnvelopeBtn_->setChecked(mode_ == 1);
    modeAdsrBtn_->setChecked(mode_ == 2);
    modeWarpBtn_->setChecked(mode_ == 3);
    sidebarStack_->setCurrentIndex(mode_);
    canvas_->setMode(mode_);
    syncEnvelopeControls();
    syncAdsrControls();
    syncWarpControls();
    pushEditVisuals();
}

void AudioClipPanel::setMode(int mode) {
    const int next = std::clamp(mode, 0, 3);
    if (mode_ == next) {
        syncModeUi();
        return;
    }
    mode_ = next;
    syncModeUi();
}

void AudioClipPanel::syncAdsrControls() {
    if (!attackSpin_) return;
    syncingControls_ = true;
    const core::AudioAdsr& adsr = ctx_.clip.audio_edit.adsr;
    attackSpin_->setValue(adsr.attack_beats);
    decaySpin_->setValue(adsr.decay_beats);
    sustainSpin_->setValue(adsr.sustain);
    releaseSpin_->setValue(adsr.release_beats);
    syncingControls_ = false;
}

void AudioClipPanel::syncEnvelopeControls() {
    if (!envelopeTargetCombo_) return;
    syncingControls_ = true;
    const QSignalBlocker block(envelopeTargetCombo_);
    envelopeTargetCombo_->setCurrentIndex(envelopeTarget_);
    syncingControls_ = false;
    if (canvas_) {
        canvas_->setEnvelopeTarget(envelopeTarget_);
        canvas_->setEnvelopePoints(envelopeForTarget());
    }
    const size_t count = envelopeForTarget().size();
    if (clearEnvelopeBtn_) clearEnvelopeBtn_->setEnabled(peaks_.valid() && count > 0);
    if (envelopeHint_) {
        envelopeHint_->setText(
            envelopeTarget_ == 0
                ? QStringLiteral("Volume envelope (0..1). Click waveform to add a point, drag "
                                 "to shape, right-click a point to remove. Frames map to "
                                 "clip-local beats.")
                : QStringLiteral("Pan envelope (-1 left .. +1 right), added onto clip/layer "
                                 "pan. Click waveform to add a point, drag to shape, "
                                 "right-click to remove."));
    }
}

void AudioClipPanel::pushEditVisuals() {
    if (!canvas_) return;
    const core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    canvas_->setProjectBpm(ctx_.projectBpm);
    canvas_->setClipLengthBeats(clipLengthBeats());
    canvas_->setEnvelopeTarget(envelopeTarget_);
    canvas_->setEnvelopePoints(envelopeForTarget());
    canvas_->setAdsr(edit.adsr);
    canvas_->setCuePoints(ctx_.clip.cue_points);
    canvas_->setWarp(edit.warp_enabled, edit.warp_mode,
                     edit.warp_bpm > 0.0 ? edit.warp_bpm : ctx_.projectBpm, edit.warp_markers,
                     edit.warp_play_start, edit.warp_play_end, edit.warp_beats);
    if (peaks_.valid() && !canvas_->dragging())
        canvas_->setRegionFrames(regionStartFrame_, regionEndFrame_);
}

void AudioClipPanel::applyAdsrEdit(bool commitUndo) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    core::AudioAdsr adsr;
    adsr.attack_beats = attackSpin_->value();
    adsr.decay_beats = decaySpin_->value();
    adsr.sustain = static_cast<float>(sustainSpin_->value());
    adsr.release_beats = releaseSpin_->value();
    adsr = adsr.fitted(clipLengthBeats());
    ctx_.clip.audio_edit.adsr = adsr;
    if (canvas_) canvas_->setAdsr(adsr);
    emitCurrentEdit(true, false, false, false, commitUndo);
}

void AudioClipPanel::applyResetAdsr() {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    ctx_.clip.audio_edit.adsr = core::AudioAdsr{};
    syncAdsrControls();
    if (canvas_) canvas_->setAdsr(ctx_.clip.audio_edit.adsr);
    emitCurrentEdit(true, false, false, false, true);
}

void AudioClipPanel::applyEnvelopeEdit(bool commitUndo) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    core::normalizeClipAudioEdit(ctx_.clip.audio_edit);
    syncEnvelopeControls();
    emitCurrentEdit(true, false, false, false, commitUndo);
}

void AudioClipPanel::clearEnvelope() {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    if (envelopeForTarget().empty()) return;
    envelopeForTarget().clear();
    if (canvas_) canvas_->setEnvelopePoints(envelopeForTarget());
    applyEnvelopeEdit(true);
}

void AudioClipPanel::onCanvasEnvelope(const std::vector<core::AudioEnvelopePoint>& points,
                                      bool commit) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    envelopeForTarget() = points;
    core::normalizeClipAudioEdit(ctx_.clip.audio_edit);
    if (canvas_) canvas_->setEnvelopePoints(envelopeForTarget());
    emitCurrentEdit(true, false, false, false, commit);
}

void AudioClipPanel::onCanvasCues(const std::vector<float>& cues, bool commit) {
    if (!ctx_.hasClip || ctx_.clipId == 0 || !ctx_.isAudioClip) return;
    std::vector<float> next;
    next.reserve(cues.size());
    const double sr = std::max(1.0, sampleRate());
    const double duration = peaks_.valid() ? totalFrames() / sr
                                            : std::max(0.0, ctx_.mediaDuration);
    for (float cue : cues) {
        double value = static_cast<double>(cue);
        if (!std::isfinite(value) || value < 0.0) continue;
        if (duration > 0.0) value = std::clamp(value, 0.0, duration);
        next.push_back(static_cast<float>(value));
    }
    std::sort(next.begin(), next.end());
    std::vector<float> deduped;
    deduped.reserve(next.size());
    for (float cue : next) {
        if (!deduped.empty() &&
            std::fabs(static_cast<double>(deduped.back()) - static_cast<double>(cue)) <
                0.001)
            continue;
        deduped.push_back(cue);
    }
    next = std::move(deduped);
    if (next.size() > kMaxClipCues) next.resize(kMaxClipCues);
    ctx_.clip.cue_points = next;
    if (canvas_) canvas_->setCuePoints(next);
    Edit edit;
    edit.cuePoints = next;
    edit.updateCuePoints = true;
    if (onEdit) onEdit(ctx_.clipId, edit, commit);
}

void AudioClipPanel::applyWarpEdit(bool commitUndo) {
    if (!ctx_.hasClip || ctx_.clipId == 0 || !ctx_.isAudioClip) return;
    core::ClipAudioEdit updated = ctx_.clip.audio_edit;
    if (updated.warp_markers.size() >= 2 && updated.warp_loop_beats > 0.0) {
        // Warp loop edits (cycle combo, brackets, Start/End spins, BPM change) already
        // snapped the window to the active grid; keep those exact beat bounds and derive
        // the canonical sample trim frames from them instead of re-quantizing to whole beats.
        const double sr = sampleRate();
        updated.source_sample_rate = sr;
        const int64_t total = peaks_.valid()
                                  ? peaks_.frames
                                  : (updated.source_frames > 0
                                         ? updated.source_frames
                                         : static_cast<int64_t>(std::llround(totalFrames())));
        if (total > 0) updated.source_frames = total;
        if (!core::audioWarpSyncTrimToWindow(updated)) fillRegionFields(updated);
        updated.clip_length_beats = core::audioWarpPlayLen(updated);
    } else {
        fillRegionFields(updated);
    }
    core::normalizeClipAudioEdit(updated);
    ctx_.clip.audio_edit = updated;
    if (updated.warp_markers.size() >= 2 && updated.warp_loop_beats > 0.0) {
        const double frameCount =
            std::max(1.0, peaks_.valid() ? static_cast<double>(peaks_.frames) : totalFrames());
        regionStartFrame_ = std::clamp(updated.source_offset_frames, 0.0, frameCount);
        const double trimLen =
            updated.source_length_frames > 0
                ? static_cast<double>(updated.source_length_frames)
                : frameCount - regionStartFrame_;
        regionEndFrame_ =
            std::clamp(regionStartFrame_ + trimLen, regionStartFrame_ + 1.0, frameCount);
        syncRegionControls();
    }
    Edit edit;
    edit.audioEdit = updated;
    edit.updateAudioEdit = true;
    pushEditVisuals();
    syncWarpControls();
    setControlsEnabled(peaks_.valid());
    if (onEdit) onEdit(ctx_.clipId, edit, commitUndo);
}

void AudioClipPanel::onCanvasWarp(const std::vector<core::AudioWarpMarker>& markers,
                                  double playStart, double playEnd, bool commit) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    if (markers.size() < 2) return;
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    const auto& oldMarkers = edit.warp_markers;
    bool markersChanged = oldMarkers.size() != markers.size();
    if (!markersChanged) {
        for (size_t i = 0; i < markers.size(); ++i) {
            if (std::fabs(markers[i].source_frame - oldMarkers[i].source_frame) > 1e-4 ||
                std::fabs(markers[i].beat - oldMarkers[i].beat) > 1e-4) {
                markersChanged = true;
                break;
            }
        }
    }
    const double oldTotal =
        oldMarkers.size() >= 2 ? oldMarkers.back().beat : markers.back().beat;
    const double oldStart = std::clamp(edit.warp_play_start, 0.0, std::max(0.0, oldTotal));
    const double oldEnd = core::audioWarpPlayEnd(edit);
    const double total = markers.back().beat;
    const double newStart = std::clamp(playStart, 0.0, std::max(0.0, total - 0.05));
    const double newEnd =
        (playEnd > newStart + 0.05) ? std::clamp(playEnd, 0.0, total) : total;
    const bool windowChanged =
        std::fabs(newStart - oldStart) > 1e-4 || std::fabs(newEnd - oldEnd) > 1e-4;

    edit.warp_enabled = true;
    edit.warp_markers = markers;
    if (edit.warp_mode.empty()) edit.warp_mode = "stretch";
    core::normalizeClipAudioEdit(edit);
    if (markersChanged && !windowChanged) {
        // Marker edit: keep the sample trim fixed and re-map the warp window onto it.
        // Explicit loop windows still get snapped back onto whole beats.
        core::audioWarpSyncWindowToTrim(edit);
        if (edit.warp_loop_beats > 0.0) {
            const double snapStep = snapEnabled_ ? effectiveSnapBeats() : 1.0;
            if (core::audioWarpQuantizeLoopToBeats(edit, snapStep))
                core::audioWarpSyncTrimToWindow(edit);
        }
    } else {
        // Trim bracket drag (or combined change): snap the window to the active BPM Snap
        // grid (Auto = visible Warp grid), then reflect the same range in the sample trim.
        const double snapStep = snapEnabled_ ? effectiveSnapBeats() : 0.0;
        if (snapStep > 1e-9 &&
            core::audioWarpSetWindowBeats(edit, newStart, newEnd, snapStep)) {
            core::audioWarpSyncTrimToWindow(edit);
        } else {
            const bool whole = newStart <= 1e-4 && newEnd >= total - 1e-4;
            edit.warp_play_start = newStart;
            edit.warp_play_end = whole ? 0.0 : std::max(newStart + 0.05, newEnd);
            edit.warp_loop_beats =
                whole ? 0.0 : std::max(0.05, edit.warp_play_end - newStart);
            core::normalizeClipAudioEdit(edit);
            core::audioWarpSyncTrimToWindow(edit);
        }
    }
    syncRegionFramesFromWarpEdit();
    applyWarpEdit(commit);
}

void AudioClipPanel::applyWarpToggle(bool enabled) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) {
        syncWarpControls();
        return;
    }
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    edit.warp_enabled = enabled;
    warpStatusMessage_.clear();
    if (enabled) {
        if (edit.warp_markers.size() < 2 || !(edit.warp_beats > 0.0)) {
            const double bpm = edit.warp_bpm > 0.0
                                   ? edit.warp_bpm
                                   : std::clamp(ctx_.projectBpm, 20.0, 400.0);
            double start = regionStartFrame_;
            double end = regionEndFrame_;
            if (!(end > start + 1.0)) {
                start = 0.0;
                end = totalFrames();
            }
            if (!core::audioWarpInitFromRange(edit, start, end, sampleRate(), bpm))
                edit.warp_enabled = false;
        } else if (edit.warp_mode.empty()) {
            edit.warp_mode = "stretch";
        }
        if (edit.warp_enabled && edit.warp_markers.size() >= 2) {
            // Default a freshly enabled warp to a whole-beat loop cycle (clamped to the
            // marker total) so its loop already lands on the project beat grid.
            const double total = edit.warp_markers.back().beat;
            if (edit.warp_loop_beats <= 0.0 && total >= 1.0 - 1e-6) {
                if (core::audioWarpSetLoopBeats(edit, std::floor(total + 1e-6))) {
                    core::audioWarpSyncTrimToWindow(edit);
                    syncRegionFramesFromWarpEdit();
                }
            }
        }
    }
    applyWarpEdit(true);
}

void AudioClipPanel::applyWarpMode(int index) {
    if (!ctx_.hasClip || !ctx_.isAudioClip) return;
    ctx_.clip.audio_edit.warp_mode = index == 1 ? "re-pitch" : "stretch";
    applyWarpEdit(true);
}

void AudioClipPanel::applyWarpBpm(bool commitUndo) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    const double bpm = std::clamp(warpBpmSpin_->value(), 20.0, 400.0);
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    const bool scaled = core::audioWarpSetBpm(edit, bpm);
    if (!scaled) {
        double start = regionStartFrame_;
        double end = regionEndFrame_;
        if (!(end > start + 1.0)) {
            start = 0.0;
            end = totalFrames();
        }
        edit.warp_bpm = bpm;
        if (!core::audioWarpInitFromRange(edit, start, end, sampleRate(), bpm)) {
            edit.warp_enabled = false;
            warpStatusMessage_ = "Range audio tidak valid untuk warp";
        }
    } else {
        edit.warp_enabled = true;
    }
    if (edit.warp_enabled && edit.warp_loop_beats > 0.0) {
        const double snapStep = snapEnabled_ ? effectiveSnapBeats() : 1.0;
        if (core::audioWarpQuantizeLoopToBeats(edit, snapStep)) {
            core::audioWarpSyncTrimToWindow(edit);
            syncRegionFramesFromWarpEdit();
        }
    }
    applyWarpEdit(commitUndo);
}

void AudioClipPanel::applyWarpWindow(bool commitUndo) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    if (edit.warp_markers.size() < 2) {
        syncWarpControls();
        return;
    }
    const double total = edit.warp_markers.back().beat;
    if (!(total > 0.05)) {
        syncWarpControls();
        return;
    }
    edit.warp_enabled = true;
    const double startValue = warpStartSpin_->value();
    const double endValue = warpEndSpin_->value();
    const double snapStep = snapEnabled_ ? effectiveSnapBeats() : 1.0;
    if (!core::audioWarpSetWindowBeats(edit, startValue, endValue, snapStep)) {
        syncWarpControls();
        return;
    }
    core::audioWarpSyncTrimToWindow(edit);
    syncRegionFramesFromWarpEdit();
    applyWarpEdit(commitUndo);
}

void AudioClipPanel::applyWarpLoop() {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid() || !warpLoopCombo_) return;
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    if (edit.warp_markers.size() < 2) {
        syncWarpControls();
        return;
    }
    const double requested = warpLoopCombo_->currentData().toDouble();
    edit.warp_enabled = true;
    warpStatusMessage_.clear();
    if (!core::audioWarpSetLoopBeats(edit, requested)) {
        syncWarpControls();
        return;
    }
    if (requested > 0.0 && edit.warp_loop_beats > 0.0 &&
        std::fabs(edit.warp_loop_beats - requested) > 1e-6) {
        warpStatusMessage_ =
            QStringLiteral("Loop %1 beat tersedia \u00b7 diminta %2 beat \u00b7 di-clamp ke beat.")
                .arg(edit.warp_loop_beats, 0, 'f', 0)
                .arg(requested, 0, 'f', 0)
                .toStdString();
    }
    core::audioWarpSyncTrimToWindow(edit);
    syncRegionFramesFromWarpEdit();
    applyWarpEdit(true);
}

void AudioClipPanel::syncRegionFramesFromWarpEdit() {
    const auto& edit = ctx_.clip.audio_edit;
    const double frameCount = std::max(1.0, totalFrames());
    regionStartFrame_ = std::clamp(edit.source_offset_frames, 0.0, frameCount);
    const double trimLen = edit.source_length_frames > 0
                               ? static_cast<double>(edit.source_length_frames)
                               : frameCount - regionStartFrame_;
    regionEndFrame_ =
        std::clamp(regionStartFrame_ + trimLen, regionStartFrame_ + 1.0, frameCount);
    syncRegionControls();
}

void AudioClipPanel::resetWarpWindow() {
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) return;
    core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    if (edit.warp_markers.size() < 2) return;
    edit.warp_enabled = true;
    core::audioWarpSetLoopBeats(edit, 0.0);
    core::normalizeClipAudioEdit(edit);
    core::audioWarpSyncTrimToWindow(edit);
    syncRegionFramesFromWarpEdit();
    applyWarpEdit(true);
}

void AudioClipPanel::syncWarpControls() {
    if (!warpEnableCheck_) return;
    syncingControls_ = true;
    const core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
    warpEnableCheck_->setChecked(edit.warp_enabled);
    {
        const QSignalBlocker block(warpModeCombo_);
        warpModeCombo_->setCurrentIndex(edit.warp_mode == "re-pitch" ? 1 : 0);
    }
    {
        const QSignalBlocker block(warpBpmSpin_);
        warpBpmSpin_->setValue(edit.warp_bpm > 0.0 ? edit.warp_bpm
                                                   : std::clamp(ctx_.projectBpm, 20.0, 400.0));
    }
    const double total = core::audioWarpTotalBeats(edit);
    const double ps = total > 0.0 ? std::clamp(edit.warp_play_start, 0.0, total) : 0.0;
    const double pe = total > 0.0 ? core::audioWarpPlayEnd(edit) : 0.0;
    const double playedBeats = std::max(0.0, pe - ps);
    if (warpLoopCombo_) {
        const QSignalBlocker block(warpLoopCombo_);
        while (warpLoopCombo_->count() > 7) warpLoopCombo_->removeItem(warpLoopCombo_->count() - 1);
        int match = -1;
        if (edit.warp_loop_beats <= 0.0) {
            match = warpLoopCombo_->findData(0.0);
        } else {
            for (int i = 0; i < warpLoopCombo_->count(); ++i) {
                if (std::fabs(warpLoopCombo_->itemData(i).toDouble() - edit.warp_loop_beats) <
                    1e-6) {
                    match = i;
                    break;
                }
            }
            if (match < 0) {
                const bool wholeBeats = std::fabs(playedBeats - std::round(playedBeats)) < 1e-6;
                warpLoopCombo_->addItem(
                    wholeBeats ? QStringLiteral("Custom \u00b7 %1 beat").arg(playedBeats, 0, 'f', 0)
                               : QStringLiteral("Custom \u00b7 %1 bt").arg(playedBeats, 0, 'f', 2),
                    playedBeats);
                match = warpLoopCombo_->count() - 1;
            }
        }
        warpLoopCombo_->setCurrentIndex(std::max(0, match));
    }
    {
        const QSignalBlocker b1(warpStartSpin_);
        const QSignalBlocker b2(warpEndSpin_);
        warpStartSpin_->setRange(0.0, std::max(0.0, total));
        warpEndSpin_->setRange(0.0, std::max(0.0, total));
        warpStartSpin_->setValue(ps);
        warpEndSpin_->setValue(pe);
    }
    if (warpInfoLabel_) {
        QString info;
        const bool hasMap = edit.warp_markers.size() >= 2;
        if (analysisBusy_) {
            info = analysisKind_ == 0 ? QStringLiteral("Mendeteksi tempo\u2026")
                                       : QStringLiteral("Mendeteksi transien\u2026");
        } else if (!peaks_.valid()) {
            info = QStringLiteral("Pilih clip audio untuk mengedit warp.");
        } else if (edit.warp_enabled && hasMap) {
            const double bpm = std::clamp(static_cast<double>(ctx_.projectBpm), 1.0, 400.0);
            const double loopBar = playedBeats / core::kWarpBarBeats;
            const double loopSecs = playedBeats * 60.0 / bpm;
            info = QStringLiteral("%1 marker \u00b7 %2 beat total \u00b7 loop %3\u2013%4 b "
                                  "(%5 bar) \u00b7 %6 s @ %7 BPM")
                       .arg(static_cast<int>(edit.warp_markers.size()))
                       .arg(total, 0, 'f', 2)
                       .arg(ps, 0, 'f', 2)
                       .arg(pe, 0, 'f', 2)
                       .arg(loopBar, 0, 'f', 2)
                       .arg(loopSecs, 0, 'f', 2)
                       .arg(bpm, 0, 'f', 1);
            if (edit.warp_bpm > 0.0)
                info += QStringLiteral(" \u00b7 clip %1 BPM").arg(edit.warp_bpm, 0, 'f', 1);
            if (!warpStatusMessage_.empty())
                info += QStringLiteral("\n%1").arg(QString::fromStdString(warpStatusMessage_));
        } else if (hasMap && !edit.warp_enabled) {
            info = QStringLiteral("Warp off \u00b7 %1 marker tersimpan")
                       .arg(static_cast<int>(edit.warp_markers.size()));
            if (!warpStatusMessage_.empty())
                info += QStringLiteral("\n%1").arg(QString::fromStdString(warpStatusMessage_));
        } else if (!warpStatusMessage_.empty()) {
            info = QString::fromStdString(warpStatusMessage_);
        } else {
            info = QStringLiteral("Deteksi tempo / BPM membuat marker. Klik strip atas untuk "
                                  "tambah marker, drag flag, klik kanan hapus; bracket cyan "
                                  "trim loop (selalu snap ke whole beat).");
        }
        warpInfoLabel_->setText(info);
    }
    syncingControls_ = false;
}

void AudioClipPanel::requestAnalysis(int kind) {
    if (!ctx_.hasClip || !ctx_.isAudioClip || ctx_.clipId == 0 || !peaks_.valid() || !pcm_ ||
        analysisBusy_)
        return;
    double start = regionStartFrame_;
    double end = regionEndFrame_;
    if (!(end > start + 256.0)) {
        start = 0.0;
        end = totalFrames();
    }
    if (!(end > start + 256.0)) return;
    AnalysisRequest request;
    request.generation = currentLoadGeneration_;
    request.kind = kind;
    request.pcm = pcm_;
    request.offsetFrames = static_cast<int64_t>(std::llround(start));
    request.lengthFrames = static_cast<int64_t>(std::llround(end - start));
    request.sampleRate = sampleRate();
    {
        std::lock_guard<std::mutex> lock(loaderMutex_);
        loaderPendingAnalysis_ = std::move(request);
    }
    startLoader();
    loaderCv_.notify_one();
    analysisBusy_ = true;
    analysisKind_ = kind;
    warpStatusMessage_.clear();
    syncWarpControls();
    setControlsEnabled(true);
}

void AudioClipPanel::consumeAnalysisResult() {
    AnalysisResult result;
    bool have = false;
    {
        std::lock_guard<std::mutex> lock(loaderMutex_);
        if (loaderAnalysisResult_) {
            result = std::move(*loaderAnalysisResult_);
            loaderAnalysisResult_.reset();
            have = true;
        }
    }
    if (!have || result.generation != currentLoadGeneration_) return;
    analysisBusy_ = false;
    if (!ctx_.hasClip || !ctx_.isAudioClip || !peaks_.valid()) {
        syncWarpControls();
        setControlsEnabled(false);
        return;
    }
    if (result.kind == 0) {
        if (result.bpm > 0.0) {
            core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
            double start = regionStartFrame_;
            double end = regionEndFrame_;
            if (!(end > start + 1.0)) {
                start = 0.0;
                end = totalFrames();
            }
            if (core::audioWarpInitFromRange(edit, start, end, sampleRate(), result.bpm)) {
                warpStatusMessage_ = QStringLiteral("Tempo terdeteksi: %1 BPM")
                                         .arg(result.bpm, 0, 'f', 1)
                                         .toStdString();
                applyWarpEdit(true);
                if (pendingTransientPin_) {
                    pendingTransientPin_ = false;
                    requestAnalysis(1);
                    return;
                }
            } else {
                pendingTransientPin_ = false;
                warpStatusMessage_ = "Range audio tidak valid untuk warp";
            }
        } else {
            pendingTransientPin_ = false;
            warpStatusMessage_ = result.error.empty() ? "Tempo tidak terdeteksi" : result.error;
        }
    } else {
        core::ClipAudioEdit& edit = ctx_.clip.audio_edit;
        if (edit.warp_markers.size() < 2) {
            warpStatusMessage_ = "Deteksi tempo dulu";
        } else if (!result.error.empty()) {
            warpStatusMessage_ = result.error;
        } else {
            auto pinned = core::audioWarpPinTransients(edit.warp_markers, result.transients, 0.25,
                                                       64);
            if (pinned.size() <= 2) {
                warpStatusMessage_ = "Tidak ada transien terdeteksi";
            } else {
                const int added = static_cast<int>(pinned.size()) - 2;
                edit.warp_markers = std::move(pinned);
                edit.warp_enabled = true;
                core::normalizeClipAudioEdit(edit);
                warpStatusMessage_ = QStringLiteral("%1 transien dipasang sebagai marker")
                                         .arg(added)
                                         .toStdString();
                applyWarpEdit(true);
            }
        }
    }
    syncWarpControls();
    setControlsEnabled(peaks_.valid());
    updateInfoLabels();
}

} // namespace rona::ui
