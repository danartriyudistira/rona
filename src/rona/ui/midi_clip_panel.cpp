#include "rona/ui/midi_clip_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <unordered_set>

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QSpinBox>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "rona/platform/midi_output.h"
#include "rona/platform/vst_host.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

/// Single-row toolbar in a horizontal scroll area: narrow docks scroll the row instead of
/// locking the MIDI Clip panel to the row's full minimum width.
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
// MidiRollCanvas: DAW Piano Roll + Drum Step Grid + Velocity/Probability Lane
// ============================================================================

class MidiRollCanvas final : public QWidget {
public:
    explicit MidiRollCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(80);
        rebuildPitchRows();
    }

    void setDrawMode(bool drawMode) {
        if (drawToolMode_ == drawMode) return;
        drawToolMode_ = drawMode;
        update();
    }
    bool isDrawMode() const { return drawToolMode_; }

    void zoomHorizontalBy(double factor, double anchorNorm = 0.5) {
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double oldVis = loopBeats / zoomX_;
        const double anchorBeat = scrollBeat_ + std::clamp(anchorNorm, 0.0, 1.0) * oldVis;
        zoomX_ = std::clamp(zoomX_ * factor, 1.0, 16.0);
        const double newVis = loopBeats / zoomX_;
        scrollBeat_ = std::clamp(anchorBeat - std::clamp(anchorNorm, 0.0, 1.0) * newVis, 0.0,
                                 std::max(0.0, loopBeats - newVis));
        update();
    }

    void resetZoomFit() {
        zoomX_ = 1.0;
        scrollBeat_ = 0.0;
        update();
    }

    void setClipState(bool hasClip, const core::MidiClipData& sourceData,
                      const core::MidiClipData* previewOrNull,
                      const std::vector<core::DrumPadVoice>& drumVoices) {
        hasClip_ = hasClip;
        baseData_ = sourceData;
        previewActive_ = (previewOrNull != nullptr);
        shownData_ = previewOrNull ? *previewOrNull : sourceData;
        drumVoices_ = drumVoices.empty() ? core::defaultDrumPadVoices(false) : drumVoices;
        clampScroll();
        rebuildPitchRows();
        computeGhostMask();
        for (auto it = selection_.begin(); it != selection_.end();) {
            if (*it >= shownData_.notes.size()) it = selection_.erase(it);
            else ++it;
        }
        if (selectedEnvelopePoint_ >= 0) {
            const core::MidiMacroEnvelope* env =
                core::findMidiMacroEnvelope(shownData_, envelopeTargetKey_);
            if (!env || selectedEnvelopePoint_ >= static_cast<int>(env->keyframes.size()))
                selectedEnvelopePoint_ = -1;
        }
        if (dragMode_ == DragMode::MoveEnvelopePoint) {
            dragMode_ = DragMode::None;
            dragEnvelopePoint_ = -1;
            envelopeDragDirty_ = false;
        }
        update();
    }

    void centerOnNotes() {
        const auto& notes = shownData_.notes;
        if (notes.empty() || shownData_.view_mode == 1) {
            topRowIdx_ = std::max(0, static_cast<int>(rows_.size()) / 2 - 8);
            update();
            return;
        }
        int sumPitch = 0;
        for (const auto& n : notes) sumPitch += n.pitch;
        const int avgPitch = sumPitch / static_cast<int>(notes.size());
        int bestIdx = 0;
        int bestDist = 999;
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            const int d = std::abs(rows_[static_cast<size_t>(i)] - avgPitch);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
            }
        }
        const int visibleRows = std::max(4, (height() - kRulerH - kVelLaneH) / rowH_);
        topRowIdx_ = std::clamp(bestIdx - visibleRows / 2, 0,
                                std::max(0, static_cast<int>(rows_.size()) - visibleRows));
        update();
    }

    QRect playheadStrip(double beat) const {
        if (width() <= 0 || height() <= 0) return QRect();
        const int keyW = keyColumnWidth();
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double vis = std::max(0.125, visibleBeats());
        const double wrapped = std::fmod(std::max(0.0, beat), loopBeats);
        const int px = keyW + static_cast<int>(std::lround(((wrapped - scrollBeat_) / vis) * gridW));
        if (px < keyW - 10 || px > width() + 10) return QRect();
        return QRect(px - 10, 0, 20, height()).intersected(rect());
    }

    void setPlayhead(double beat, bool playing) {
        if (!playing && !playheadActive_) return;
        if (playing && playheadActive_ && std::fabs(playheadBeat_ - beat) < 0.012) return;
        QRect dirty;
        if (playheadActive_) dirty = dirty.united(playheadStrip(playheadBeat_));
        dirty = dirty.united(playheadStrip(beat));
        playheadBeat_ = beat;
        playheadActive_ = playing;
        if (!dirty.isEmpty()) update(dirty);
    }

    double playheadBeat() const { return playheadBeat_; }
    bool playheadActive() const { return playheadActive_; }

    std::vector<size_t> selectedIndices() const {
        std::vector<size_t> out(selection_.begin(), selection_.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    void clearSelection() {
        selection_.clear();
        update();
    }

    std::function<void()> onCreateRequested;
    std::function<void(const core::MidiClipData& nextData, bool pushUndo)> onNotesEdited;
    std::function<void(int pitch, float vel, bool on)> onAudition;
    std::function<void()> onSelectionChanged;
    std::function<void(bool drawMode)> onDrawModeChanged;
    std::function<void()> onTogglePlayRequested;
    std::function<void(double beat)> onSeekBeatRequested;
    std::function<void()> onExitEnvelopeRequested;

    /// Enters/leaves Envelope Synth Macros editing for `key` in the piano roll area.
    void setEnvelopeEditing(bool active, const std::string& key, const QString& label,
                            const core::MidiMacroBinding& binding, float baseNorm) {
        envelopeEditActive_ = active && !key.empty();
        envelopeTargetKey_ = key;
        envelopeTargetLabel_ = label;
        envelopeBinding_ = binding;
        envelopeBaseNorm_ = std::clamp(baseNorm, 0.0f, 1.0f);
        selectedEnvelopePoint_ = -1;
        if (dragMode_ == DragMode::MoveEnvelopePoint) {
            dragMode_ = DragMode::None;
            dragEnvelopePoint_ = -1;
            envelopeDragDirty_ = false;
        }
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPainter p(this);
        const QRect dirtyRect = event ? event->rect() : rect();
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(rect(), ui::themedColor("#0F1114"));

        if (!hasClip_) {
            p.setRenderHint(QPainter::Antialiasing, true);
            const QRect box = rect().adjusted(24, 18, -24, -18);
            p.setPen(QPen(ui::themedColor("#2A3038"), 1.2, Qt::DashLine));
            p.setBrush(ui::themedColor("#14171B"));
            p.drawRoundedRect(box, 6, 6);
            QFont f = p.font();
            f.setPixelSize(13);
            f.setBold(true);
            p.setFont(f);
            p.setPen(ui::themedColor("#80FFD2"));
            p.drawText(box.adjusted(0, -14, 0, 0), Qt::AlignCenter,
                       QStringLiteral("+ Click Here to Create a DAW MIDI Clip on This Slot"));
            f.setPixelSize(11);
            f.setBold(false);
            p.setFont(f);
            p.setPen(ui::themedColor("#7D8590"));
            p.drawText(box.adjusted(0, 18, 0, 0), Qt::AlignCenter,
                       QStringLiteral("1 Layer = 1 Instrument / VST / MIDI Out Track · Multiple MIDI Clips per Layer"));
            return;
        }

        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = keyColumnWidth();
        const int gridLeft = keyW;
        const int gridW = std::max(40, width() - gridLeft);
        const int rollTop = kRulerH;
        const int velTop = std::max(rollTop + 40, height() - kVelLaneH);
        const int rollH = velTop - rollTop;
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double visBeats = visibleBeats();
        const double viewEndBeat = scrollBeat_ + visBeats;
        const double stepBeats = gridStepBeats();

        const int visRows = std::max(1, rollH / rowH_);
        const int maxTop = std::max(0, static_cast<int>(rows_.size()) - visRows);
        topRowIdx_ = std::clamp(topRowIdx_, 0, maxTop);

        // 1. Top Bar / Beat Ruler (+ Horizontal Zoom Overview Thumb when zoomed in)
        p.fillRect(QRect(0, 0, width(), kRulerH), ui::themedColor("#16191E"));
        p.setPen(ui::themedColor("#282D35"));
        p.drawLine(0, kRulerH - 1, width(), kRulerH - 1);

        if (zoomX_ > 1.01) {
            const QRect ovTrack(gridLeft, 1, gridW, 5);
            p.fillRect(ovTrack, ui::themedColor("#0D0F13"));
            const int thumbX =
                gridLeft + static_cast<int>(std::lround((scrollBeat_ / loopBeats) * gridW));
            const int thumbW =
                std::max(16, static_cast<int>(std::lround((visBeats / loopBeats) * gridW)));
            p.fillRect(QRect(thumbX, 1, std::min(thumbW, width() - thumbX), 5),
                       ui::themedColor("#3E8E78"));
        }

        QFont rf = p.font();
        rf.setPixelSize(9);
        rf.setBold(true);
        p.setFont(rf);

        // Tool mode badge in top-left corner above Piano Keys
        p.setPen(ui::themedColor("#7E8896"));
        p.drawText(QRect(3, 0, keyW - 6, kRulerH), Qt::AlignCenter,
                   drawToolMode_ ? QStringLiteral("DRAW") : QStringLiteral("SEL"));

        const int firstBeatInt = std::max(0, static_cast<int>(std::floor(scrollBeat_)));
        const int lastBeatInt =
            std::min(static_cast<int>(std::ceil(loopBeats)), static_cast<int>(std::ceil(viewEndBeat)));
        const double pxPerBeat = gridW / std::max(0.25, visBeats);
        for (int b = firstBeatInt; b <= lastBeatInt; ++b) {
            const int x = beatToX(static_cast<double>(b));
            if (x < gridLeft - 2 || x > width() + 2) continue;
            if (x < dirtyRect.left() - 2 || x > dirtyRect.right() + 2) continue;
            const bool isBar = (b % 4 == 0);
            p.setPen(isBar ? ui::themedColor("#4E5868") : ui::themedColor("#292E36"));
            p.drawLine(x, isBar ? 5 : 12, x, kRulerH - 1);
            if (isBar && b < static_cast<int>(std::ceil(loopBeats))) {
                p.setPen(ui::themedColor("#B6C0CE"));
                p.drawText(QRect(x + 4, 4, 44, kRulerH - 4), Qt::AlignLeft | Qt::AlignVCenter,
                           QStringLiteral("%1").arg(b / 4 + 1));
            } else if (!isBar && pxPerBeat >= 32.0 && b < static_cast<int>(std::ceil(loopBeats))) {
                p.setPen(ui::themedColor("#66707E"));
                p.drawText(QRect(x + 3, 4, 36, kRulerH - 4), Qt::AlignLeft | Qt::AlignVCenter,
                           QStringLiteral("%1.%2").arg(b / 4 + 1).arg((b % 4) + 1));
            }
        }

        // 2. Pitch / Drum Rows + Piano Keys / Pad Labels
        static constexpr bool kBlackKey[12] = {
            false, true, false, true, false, false, true, false, true, false, true, false};

        for (int vis = 0; vis <= visRows; ++vis) {
            const int rIdx = topRowIdx_ + vis;
            if (rIdx >= static_cast<int>(rows_.size())) break;
            const int y = rollTop + vis * rowH_;
            if (y >= velTop) break;
            const int h = std::min(rowH_, velTop - y);
            const int pitch = rows_[static_cast<size_t>(rIdx)];
            const int pc = ((pitch % 12) + 12) % 12;
            const bool inScale = !shownData_.scale_enabled ||
                                 core::isPitchInMidiClipScale(pitch, shownData_.scale_root,
                                                              shownData_.scale_mode);
            const bool isRoot = (pc == (shownData_.scale_root % 12));

            QColor rowBg;
            if (isDrum) {
                rowBg = (vis % 2 == 0) ? ui::themedColor("#14171C") : ui::themedColor("#111418");
            } else if (isRoot && shownData_.scale_enabled) {
                rowBg = ui::themedColor("#182224");
            } else if (!inScale) {
                rowBg = ui::themedColor("#0C0E11");
            } else {
                rowBg = kBlackKey[pc] ? ui::themedColor("#121519") : ui::themedColor("#161A1F");
            }
            p.fillRect(QRect(gridLeft, y, gridW, h), rowBg);
            p.setPen(isRoot && !isDrum ? ui::themedColor("#243638") : ui::themedColor("#1D2128"));
            p.drawLine(gridLeft, y + h - 1, width(), y + h - 1);

            const QRect keyRect(0, y, keyW - 1, h);
            const bool auditioned = (auditionPitch_ == pitch);
            if (isDrum) {
                p.fillRect(keyRect, auditioned ? ui::themedColor("#24483E") : ui::themedColor("#181C22"));
                p.setPen(ui::themedColor("#262B34"));
                p.drawLine(0, y + h - 1, keyW - 1, y + h - 1);
                p.setPen(auditioned ? ui::themedColor("#80FFD2") : ui::themedColor("#C6CDD7"));
                rf.setPixelSize(9);
                rf.setBold(false);
                p.setFont(rf);
                p.drawText(keyRect.adjusted(6, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter,
                           drumLabelForPitch(pitch));
            } else {
                const bool black = kBlackKey[pc];
                p.fillRect(keyRect, auditioned ? ui::themedColor("#80FFD2")
                                    : black    ? ui::themedColor("#181B20")
                                               : ui::themedColor("#2A2F37"));
                p.setPen(ui::themedColor("#111317"));
                p.drawLine(0, y + h - 1, keyW - 1, y + h - 1);
                if (pc == 0 || isRoot || h >= 13) {
                    rf.setPixelSize(8);
                    rf.setBold(pc == 0 || isRoot);
                    p.setFont(rf);
                    p.setPen(auditioned ? ui::themedColor("#0B0D10")
                             : isRoot   ? ui::themedColor("#80FFD2")
                             : black    ? ui::themedColor("#8D95A2")
                                        : ui::themedColor("#DCE2EC"));
                    const int oct = (pitch / 12) - 1;
                    p.drawText(keyRect.adjusted(4, 0, -3, 0), Qt::AlignRight | Qt::AlignVCenter,
                               QStringLiteral("%1%2")
                                   .arg(QLatin1String(core::midiClipKeyName(pc)))
                                   .arg(oct));
                }
            }
        }
        p.setPen(ui::themedColor("#2A3039"));
        p.drawLine(keyW - 1, 0, keyW - 1, height());

        // 3. Vertical Beat & Grid Subdivision Lines
        const int firstStep = std::max(0, static_cast<int>(std::floor(scrollBeat_ / stepBeats)));
        const int lastStep = std::min(static_cast<int>(std::lround(loopBeats / stepBeats)),
                                      static_cast<int>(std::ceil(viewEndBeat / stepBeats)));
        if ((lastStep - firstStep) <= 512) {
            for (int s = std::max(1, firstStep); s < lastStep; ++s) {
                const double beat = s * stepBeats;
                const int x = beatToX(beat);
                if (x <= gridLeft || x >= width()) continue;
                if (x < dirtyRect.left() - 2 || x > dirtyRect.right() + 2) continue;
                const bool isBar = std::fabs(std::fmod(beat, 4.0)) < 1e-4;
                const bool isBeat = std::fabs(std::fmod(beat, 1.0)) < 1e-4;
                p.setPen(isBar ? ui::themedColor("#3A4350") : isBeat ? ui::themedColor("#262C36") : ui::themedColor("#1A1E24"));
                p.drawLine(x, rollTop, x, velTop);
            }
        }

        // 4. Velocity / Probability (Chance) Lane Background + Toggle Pill
        p.fillRect(QRect(0, velTop, width(), height() - velTop), ui::themedColor("#121519"));
        p.setPen(ui::themedColor("#2A3038"));
        p.drawLine(0, velTop, width(), velTop);

        const QRect laneToggleRect(3, velTop + 4, keyW - 7, 16);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(laneChanceMode_ ? ui::themedColor("#9F67FF") : ui::themedColor("#355E52"), 1.0));
        p.setBrush(laneChanceMode_ ? ui::themedColor("#241938") : ui::themedColor("#172622"));
        p.drawRoundedRect(laneToggleRect, 3.0, 3.0);
        rf.setPixelSize(8);
        rf.setBold(true);
        p.setFont(rf);
        p.setPen(laneChanceMode_ ? ui::themedColor("#D7B8FF") : ui::themedColor("#80FFD2"));
        p.drawText(laneToggleRect, Qt::AlignCenter,
                   laneChanceMode_ ? QStringLiteral("CHC %") : QStringLiteral("VEL"));

        // 5. Notes & Velocity/Probability Stalks (clipped to grid region)
        p.save();
        p.setClipRect(QRect(gridLeft, rollTop, gridW, height() - rollTop));
        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            const core::MidiClipNote& n = shownData_.notes[i];
            if (n.start + n.length < scrollBeat_ - 0.1 || n.start > viewEndBeat + 0.1) continue;

            const int x0 = beatToX(n.start);
            const int x1 = beatToX(n.start + n.length);
            if (x1 < dirtyRect.left() - 8 || x0 > dirtyRect.right() + 8) continue;
            const int nw = std::max(isDrum ? 8 : 5, x1 - x0 - 1);

            const bool sel = selection_.count(i) > 0;
            const bool ghost = (i < ghostMask_.size() && ghostMask_[i]);

            // Stalk in bottom lane (Velocity or Chance)
            const float laneVal =
                laneChanceMode_ ? std::clamp(n.chance, 0.0f, 1.0f) : std::clamp(n.velocity, 0.0f, 1.0f);
            const int velAreaH = std::max(10, height() - velTop - 6);
            const int stalkH = std::max(2, static_cast<int>(std::lround(laneVal * velAreaH)));
            const int stalkY = height() - 3 - stalkH;
            QColor velCol = ghost            ? ui::themedColor("#FFBD4A")
                            : sel            ? ui::themedColor("#FFFFFF")
                            : laneChanceMode_ ? ui::themedColor("#B983FF")
                                             : ui::themedColor("#80FFD2");
            velCol.setAlphaF(0.42f + 0.58f * laneVal);
            p.setPen(QPen(velCol, 2.0));
            p.drawLine(x0 + 2, height() - 3, x0 + 2, stalkY);
            p.setPen(Qt::NoPen);
            p.setBrush(velCol);
            p.drawEllipse(QPointF(x0 + 2.0, stalkY), 2.3, 2.3);

            // Note rectangle on roll
            const int rIdx = rowIndexOfPitch(n.pitch);
            if (rIdx < topRowIdx_ || rIdx > topRowIdx_ + visRows) continue;
            const int ny = rollTop + (rIdx - topRowIdx_) * rowH_ + 1;
            if (ny >= velTop - 2) continue;
            const int nh = std::max(4, std::min(rowH_ - 2, velTop - ny - 1));
            const QRectF nRect(x0, ny, nw, nh);

            // Note colours: selected notes are solid white; unselected notes are a clearly
            // readable light grey. Generated preview "ghost" notes keep their amber hint
            // (still turning white while selected) so previews stay distinguishable.
            QColor fill;
            if (sel) {
                fill = ui::themedColor("#FFFFFF");
            } else if (ghost) {
                fill = ui::themedColor("#E5A93B");
                fill = fill.darker(static_cast<int>(145 - n.velocity * 50));
            } else {
                fill = ui::themedColor("#C6CBD2");
                fill = fill.darker(
                    100 + static_cast<int>(std::lround((1.0f - std::clamp(n.velocity, 0.0f, 1.0f)) * 16.0f)));
            }

            if (ghost) {
                QColor wash = fill;
                wash.setAlpha(sel ? 235 : 150);
                p.setBrush(wash);
                p.setPen(QPen(sel ? ui::themedColor("#FFFFFF") : ui::themedColor("#FFD479"),
                              sel ? 1.5 : 1.6));
            } else {
                p.setBrush(fill);
                p.setPen(QPen(sel ? ui::themedColor("#FFFFFF") : ui::themedColor("#0B0E11"),
                              sel ? 1.5 : 0.9));
            }
            p.drawRoundedRect(nRect, isDrum ? 3.0 : 2.2, isDrum ? 3.0 : 2.2);

            // Probability indicator dot/bar when note has chance < 100%
            if (n.chance < 0.99f && nw >= 10 && nh >= 8) {
                p.setPen(Qt::NoPen);
                p.setBrush(ui::themedColor(QColor(185, 131, 255, 220)));
                p.drawRect(QRectF(x0 + 2.0, ny + nh - 2.6, (nw - 4.0) * std::clamp(n.chance, 0.0f, 1.0f), 1.8));
            }
        }

        // Lane Ramp Line preview
        if (dragMode_ == DragMode::LaneRamp) {
            p.setPen(QPen(laneChanceMode_ ? ui::themedColor("#D7B8FF") : ui::themedColor("#80FFD2"), 1.5, Qt::DashLine));
            p.drawLine(dragStartPos_, dragCurPos_);
        }

        // 5B. Envelope Synth Macros overlay (per-clip macro keyframes drawn over the roll)
        if (envelopeEditActive_ && !envelopeTargetKey_.empty()) {
            const QRect envRect(gridLeft, rollTop, gridW, velTop - rollTop);
            if (envRect.width() > 8 && envRect.height() > 12) {
                p.save();
                p.setClipRect(envRect);
                p.setRenderHint(QPainter::Antialiasing, true);
                // Translucent wash keeps the note grid visible underneath while the envelope
                // curve stays clearly readable over it.
                p.fillRect(envRect, ui::themedColor(QColor(8, 11, 15, 135)));
                for (float guide : {0.25f, 0.5f, 0.75f}) {
                    const int gy = envelopeYForNorm(guide);
                    p.setPen(QPen(ui::themedColor(QColor(128, 255, 210, 34)), 1.0, Qt::DotLine));
                    p.drawLine(gridLeft, gy, width(), gy);
                }
                const int baseY = envelopeYForNorm(envelopeBaseNorm_);
                p.setPen(QPen(ui::themedColor(QColor(154, 163, 176, 130)), 1.0, Qt::DashLine));
                p.drawLine(gridLeft, baseY, width(), baseY);
                QFont hf = p.font();
                hf.setPixelSize(9);
                hf.setBold(false);
                p.setFont(hf);
                p.setPen(ui::themedColor("#9AA3B0"));
                p.drawText(QRect(gridLeft + 5, baseY - 13, 140, 12),
                           Qt::AlignLeft | Qt::AlignVCenter,
                           QStringLiteral("base %1").arg(envelopeValueText(envelopeBaseNorm_)));

                const core::MidiMacroEnvelope* env =
                    core::findMidiMacroEnvelope(shownData_, envelopeTargetKey_);
                const QColor curveCol = ui::themedColor("#FFCE6B");
                const QColor accent = ui::themedColor("#80FFD2");
                if (env && !env->keyframes.empty()) {
                    const double loopBeats =
                        std::max(1.0, static_cast<double>(shownData_.length_beats));
                    const int x0 = std::max(gridLeft, beatToX(0.0));
                    const int x1 = std::min(width(), beatToX(loopBeats));
                    QPainterPath line;
                    bool started = false;
                    for (int x = x0; x <= x1; x += 2) {
                        const double b = beatAtX(x);
                        const float v = core::midiMacroEnvelopeValue(*env, b);
                        const QPointF pt(x, envelopeYForNorm(v));
                        if (!started) {
                            line.moveTo(pt);
                            started = true;
                        } else {
                            line.lineTo(pt);
                        }
                    }
                    if (started && x1 > x0) {
                        QPainterPath fill = line;
                        fill.lineTo(x1, velTop);
                        fill.lineTo(x0, velTop);
                        fill.closeSubpath();
                        p.setPen(Qt::NoPen);
                        p.setBrush(QColor(255, 206, 107, 38));
                        p.drawPath(fill);
                        p.setPen(QPen(curveCol, 2.0));
                        p.setBrush(Qt::NoBrush);
                        p.drawPath(line);
                    }
                    for (size_t k = 0; k < env->keyframes.size(); ++k) {
                        const core::MidiMacroKeyframe& kf = env->keyframes[k];
                        const int px = beatToX(kf.beat);
                        const int py = envelopeYForNorm(kf.value);
                        if (px < gridLeft - 8 || px > width() + 8) continue;
                        const bool sel = static_cast<int>(k) == selectedEnvelopePoint_;
                        p.setPen(QPen(ui::themedColor("#101317"), 1.5));
                        p.setBrush(sel ? accent : curveCol);
                        p.drawEllipse(QPointF(px, py), sel ? 5.5 : 4.0, sel ? 5.5 : 4.0);
                    }
                }

                QFont hudFont = p.font();
                hudFont.setPixelSize(9);
                hudFont.setBold(true);
                p.setFont(hudFont);
                const QString hudText =
                    QStringLiteral("ENVELOPE SYNTH MACROS \u00b7 %1   click: add keyframe \u00b7 drag: move \u00b7 right-click: delete \u00b7 Alt: free \u00b7 Esc: notes")
                        .arg(envelopeTargetLabel_.toUpper());
                const QRect hudRect(gridLeft + 6, rollTop + 5,
                                    std::max(80, gridW - 12), 17);
                p.setPen(Qt::NoPen);
                p.setBrush(ui::themedColor(QColor(12, 15, 19, 220)));
                p.drawRoundedRect(hudRect, 3, 3);
                p.setPen(curveCol);
                p.drawText(hudRect.adjusted(6, 0, -6, 0),
                           Qt::AlignVCenter | Qt::AlignLeft,
                           p.fontMetrics().elidedText(hudText, Qt::ElideRight,
                                                      hudRect.width() - 12));
                if (!env || env->keyframes.empty()) {
                    QFont cf = p.font();
                    cf.setPixelSize(11);
                    cf.setBold(false);
                    p.setFont(cf);
                    p.setPen(ui::themedColor("#FFE0A3"));
                    const QRect hintRect(gridLeft + 16, rollTop + envRect.height() / 2 - 18,
                                         std::max(40, gridW - 32), 36);
                    p.drawText(hintRect, Qt::AlignCenter | Qt::TextWordWrap,
                               QStringLiteral("Click in the piano roll to add the first %1 keyframe")
                                   .arg(envelopeTargetLabel_));
                }
                p.restore();
            }
        }

        // 6. Rubber-band Marquee Selection
        if (dragMode_ == DragMode::Marquee) {
            const QRect mRect = QRect(dragStartPos_, dragCurPos_).normalized();
            p.setPen(QPen(ui::themedColor("#80FFD2"), 1.1, Qt::DashLine));
            p.setBrush(ui::themedColor(QColor(128, 255, 210, 32)));
            p.drawRect(mRect);
        }
        p.restore();

        // 7. Live Moving Playhead
        if (playheadActive_ && loopBeats > 0.0) {
            const double wrapped = std::fmod(std::max(0.0, playheadBeat_), loopBeats);
            const int px = beatToX(wrapped);
            if (px >= gridLeft && px <= width()) {
                p.setPen(QPen(ui::themedColor("#80FFD2"), 1.6));
                p.drawLine(px, 0, px, height());
                QPainterPath tri;
                tri.moveTo(px - 4.5, 0.0);
                tri.lineTo(px + 4.5, 0.0);
                tri.lineTo(px, 7.0);
                tri.closeSubpath();
                p.setPen(Qt::NoPen);
                p.setBrush(ui::themedColor("#80FFD2"));
                p.drawPath(tri);
            }
        }
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        setFocus();
        if (!hasClip_ || e->button() != Qt::LeftButton) return;
        const int keyW = keyColumnWidth();
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        const QPoint pos = e->pos();

        // Double-click Beat Ruler resets horizontal zoom to 100% Fit
        if (pos.x() >= keyW && pos.y() < kRulerH) {
            resetZoomFit();
            return;
        }
        if (pos.x() < keyW || pos.y() < kRulerH || pos.y() >= velTop) return;

        // In Envelope Synth Macros mode, double-click near a keyframe deletes it and never
        // falls through to note creation.
        if (envelopeEditActive_ && !envelopeTargetKey_.empty()) {
            const int hit = envelopePointAt(pos);
            if (hit >= 0) {
                core::MidiClipData next = shownData_;
                if (core::MidiMacroEnvelope* env =
                        core::findMidiMacroEnvelope(next, envelopeTargetKey_)) {
                    if (hit < static_cast<int>(env->keyframes.size()))
                        env->keyframes.erase(env->keyframes.begin() + hit);
                    if (env->keyframes.empty()) {
                        next.synth_macro_envelopes.erase(
                            std::remove_if(next.synth_macro_envelopes.begin(),
                                           next.synth_macro_envelopes.end(),
                                           [this](const core::MidiMacroEnvelope& e) {
                                               return e.key == envelopeTargetKey_;
                                           }),
                            next.synth_macro_envelopes.end());
                    }
                }
                selectedEnvelopePoint_ = -1;
                if (onNotesEdited) onNotesEdited(next, true);
            }
            return;
        }

        // Ableton Live gesture: double-clicking an existing note deletes it;
        // double-clicking empty roll space places a new note (in BOTH Select and Draw modes!).
        bool rightEdge = false;
        const int hitIdx = noteAtPoint(pos, rightEdge);
        if (hitIdx >= 0) {
            core::MidiClipData next = shownData_;
            next.notes.erase(next.notes.begin() + hitIdx);
            selection_.clear();
            if (onSelectionChanged) onSelectionChanged();
            if (onNotesEdited) onNotesEdited(next, true);
            return;
        }
        placeNewNoteAtPoint(pos, e->modifiers(), true);
    }

    void mousePressEvent(QMouseEvent* e) override {
        setFocus();
        if (!hasClip_) {
            if (e->button() == Qt::LeftButton && onCreateRequested) onCreateRequested();
            return;
        }

        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = keyColumnWidth();
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        const QPoint pos = e->pos();

        // Middle-mouse drag pans horizontally & vertically
        if (e->button() == Qt::MiddleButton) {
            dragMode_ = DragMode::PanView;
            dragStartPos_ = pos;
            panAnchorScrollBeat_ = scrollBeat_;
            panAnchorTopRow_ = topRowIdx_;
            setCursor(Qt::ClosedHandCursor);
            return;
        }

        // Top-left Draw/Select corner toggle
        if (pos.x() < keyW && pos.y() < kRulerH && e->button() == Qt::LeftButton) {
            drawToolMode_ = !drawToolMode_;
            if (onDrawModeChanged) onDrawModeChanged(drawToolMode_);
            update();
            return;
        }

        // Top Beat Ruler: Overview Scrollbar (top 6px when zoomed) or Playhead Scrub/Seek!
        if (pos.x() >= keyW && pos.y() < kRulerH && e->button() == Qt::LeftButton) {
            if (zoomX_ > 1.01 && pos.y() <= 6) {
                dragMode_ = DragMode::OverviewScroll;
                applyOverviewScrollAtX(pos.x());
                return;
            }
            dragMode_ = DragMode::RulerScrub;
            if (onSeekBeatRequested) onSeekBeatRequested(beatAtX(pos.x()));
            return;
        }

        // Bottom-left VEL / CHC lane toggle button
        if (pos.x() < keyW && pos.y() >= velTop && e->button() == Qt::LeftButton) {
            laneChanceMode_ = !laneChanceMode_;
            update();
            return;
        }

        // 1. Left Piano Key / Drum Pad: Alt+Click selects every note on that pitch;
        // plain click/drag still auditions the key/pad.
        if (pos.x() < keyW && pos.y() >= kRulerH && pos.y() < velTop) {
            const int pitch = pitchAtY(pos.y());
            if (pitch >= 0) {
                if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::AltModifier)) {
                    if (!(e->modifiers() & Qt::ShiftModifier)) selection_.clear();
                    for (size_t i = 0; i < shownData_.notes.size(); ++i) {
                        if (shownData_.notes[i].pitch == pitch) selection_.insert(i);
                    }
                    if (onSelectionChanged) onSelectionChanged();
                    update();
                    return;
                }
                auditionPitch_ = pitch;
                dragMode_ = DragMode::KeyAudition;
                if (onAudition) onAudition(pitch, 0.88f, true);
                update();
            }
            return;
        }

        // 2. Velocity / Probability Lane Sculpting (Left-drag = single/selected sweep; Right/Ctrl-drag = Ramp Line!)
        if (pos.x() >= keyW && pos.y() >= velTop) {
            workingData_ = shownData_;
            if (e->button() == Qt::RightButton ||
                (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier))) {
                dragMode_ = DragMode::LaneRamp;
                dragStartPos_ = pos;
                dragCurPos_ = pos;
                update();
                return;
            }
            if (e->button() == Qt::LeftButton) {
                dragMode_ = DragMode::VelocitySweep;
                applyLaneValueAtPoint(pos);
                return;
            }
            return;
        }

        if (pos.x() < keyW || pos.y() < kRulerH || pos.y() >= velTop) return;

        // 2B. Envelope Synth Macros editing in the piano roll area: left click adds/drags
        // a keyframe, right click removes the keyframe under the cursor.
        if (envelopeEditActive_ && !envelopeTargetKey_.empty()) {
            const int hit = envelopePointAt(pos);
            if (e->button() == Qt::RightButton) {
                if (hit >= 0) {
                    core::MidiClipData next = shownData_;
                    if (core::MidiMacroEnvelope* env =
                            core::findMidiMacroEnvelope(next, envelopeTargetKey_)) {
                        if (hit < static_cast<int>(env->keyframes.size()))
                            env->keyframes.erase(env->keyframes.begin() + hit);
                        if (env->keyframes.empty()) {
                            next.synth_macro_envelopes.erase(
                                std::remove_if(next.synth_macro_envelopes.begin(),
                                               next.synth_macro_envelopes.end(),
                                               [this](const core::MidiMacroEnvelope& en) {
                                                   return en.key == envelopeTargetKey_;
                                               }),
                                next.synth_macro_envelopes.end());
                        }
                    }
                    selectedEnvelopePoint_ = -1;
                    if (onNotesEdited) onNotesEdited(next, true);
                }
                return;
            }
            if (e->button() != Qt::LeftButton) return;
            workingData_ = shownData_;
            core::MidiMacroEnvelope& env =
                core::ensureMidiMacroEnvelope(workingData_, envelopeTargetKey_);
            if (hit >= 0) {
                dragEnvelopePoint_ = hit;
                envelopeDragDirty_ = false;
            } else {
                double beat = beatAtX(pos.x());
                if (!(e->modifiers() & Qt::AltModifier)) {
                    const double step = gridStepBeats();
                    beat = std::round(beat / step) * step;
                }
                beat = std::clamp(beat, 0.0,
                                  static_cast<double>(workingData_.length_beats));
                core::MidiMacroKeyframe kf;
                kf.beat = beat;
                kf.value = envelopeNormAtY(pos.y());
                env.keyframes.push_back(kf);
                core::normalizeMidiMacroEnvelope(env, workingData_.length_beats);
                dragEnvelopePoint_ = -1;
                for (size_t k = 0; k < env.keyframes.size(); ++k) {
                    if (std::fabs(env.keyframes[k].beat - kf.beat) < 1e-4 &&
                        std::fabs(env.keyframes[k].value - kf.value) < 1e-4) {
                        dragEnvelopePoint_ = static_cast<int>(k);
                        break;
                    }
                }
                envelopeDragDirty_ = true;
            }
            selectedEnvelopePoint_ = dragEnvelopePoint_;
            dragMode_ = DragMode::MoveEnvelopePoint;
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
            return;
        }

        // 3. Hit-test existing notes
        bool hitRightEdge = false;
        const int hitIdx = noteAtPoint(pos, hitRightEdge);

        if (e->button() == Qt::RightButton) {
            if (hitIdx >= 0) {
                core::MidiClipData next = shownData_;
                next.notes.erase(next.notes.begin() + hitIdx);
                selection_.clear();
                if (onSelectionChanged) onSelectionChanged();
                if (onNotesEdited) onNotesEdited(next, true);
            }
            return;
        }

        if (e->button() != Qt::LeftButton) return;

        if (hitIdx >= 0) {
            const size_t idx = static_cast<size_t>(hitIdx);
            if (e->modifiers() & Qt::ShiftModifier) {
                if (selection_.count(idx)) selection_.erase(idx);
                else selection_.insert(idx);
                if (onSelectionChanged) onSelectionChanged();
                update();
                return;
            }

            // DAW Drum Step Grid behavior: plain left-click in Draw mode toggles an existing drum hit OFF!
            if (isDrum && drawToolMode_ && !(e->modifiers() & (Qt::AltModifier | Qt::ControlModifier)) &&
                selection_.size() <= 1) {
                core::MidiClipData next = shownData_;
                next.notes.erase(next.notes.begin() + hitIdx);
                selection_.clear();
                if (onSelectionChanged) onSelectionChanged();
                if (onNotesEdited) onNotesEdited(next, true);
                return;
            }

            if (!selection_.count(idx)) {
                selection_.clear();
                selection_.insert(idx);
                if (onSelectionChanged) onSelectionChanged();
            }

            if (!isDrum) {
                lastNoteLengthBeats_ = std::max(0.0625, shownData_.notes[idx].length);
            }

            workingData_ = shownData_;

            // Alt+Drag or Ctrl+Drag on selected note(s): duplicate notes in-place and drag the copies!
            if (!hitRightEdge && (e->modifiers() & (Qt::AltModifier | Qt::ControlModifier))) {
                std::unordered_set<size_t> dupSelection;
                std::vector<size_t> origSel(selection_.begin(), selection_.end());
                std::sort(origSel.begin(), origSel.end());
                int newDragNote = hitIdx;
                for (size_t sIdx : origSel) {
                    if (sIdx >= workingData_.notes.size()) continue;
                    const size_t copyIdx = workingData_.notes.size();
                    workingData_.notes.push_back(workingData_.notes[sIdx]);
                    dupSelection.insert(copyIdx);
                    if (static_cast<int>(sIdx) == hitIdx) {
                        newDragNote = static_cast<int>(copyIdx);
                    }
                }
                selection_ = std::move(dupSelection);
                dragNoteIdx_ = newDragNote;
            } else {
                dragNoteIdx_ = hitIdx;
            }

            origDragNotes_ = workingData_.notes;
            dragAnchorBeat_ = beatAtX(pos.x());
            dragAnchorPitch_ = pitchAtY(pos.y());
            dragMode_ = (hitRightEdge && !isDrum) ? DragMode::ResizeNote : DragMode::MoveNotes;
            if (onAudition && dragNoteIdx_ >= 0 &&
                static_cast<size_t>(dragNoteIdx_) < workingData_.notes.size()) {
                const auto& n = workingData_.notes[static_cast<size_t>(dragNoteIdx_)];
                auditionPitch_ = n.pitch;
                onAudition(n.pitch, n.velocity, true);
            }
            update();
            return;
        }

        // Empty roll space:
        // Select Mode or Shift+Drag in Draw Mode starts rubber-band Marquee selection at once.
        if (!drawToolMode_ || (e->modifiers() & Qt::ShiftModifier)) {
            dragMode_ = DragMode::Marquee;
            dragStartPos_ = pos;
            dragCurPos_ = pos;
            selection_.clear();
            if (onSelectionChanged) onSelectionChanged();
            update();
            return;
        }

        // Draw Mode piano roll: a plain click still places a note, but moving the pointer
        // past the drag threshold switches to marquee selection (decided in mouseMoveEvent).
        if (!isDrum) {
            dragMode_ = DragMode::PendingDraw;
            dragStartPos_ = pos;
            dragCurPos_ = pos;
            dragModifiers_ = e->modifiers();
            return;
        }

        // Drum Grid Draw Mode: place a new hit (or start Drum Step paint-sweep).
        placeNewNoteAtPoint(pos, e->modifiers(), false);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!hasClip_) return;
        const QPoint pos = e->pos();
        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = keyColumnWidth();
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);

        if (dragMode_ == DragMode::None) {
            if (pos.x() >= keyW && pos.y() < kRulerH) {
                setCursor(Qt::PointingHandCursor);
                return;
            }
            if (envelopeEditActive_ && !envelopeTargetKey_.empty() && pos.x() >= keyW &&
                pos.y() >= kRulerH && pos.y() < velTop) {
                setCursor(envelopePointAt(pos) >= 0 ? Qt::OpenHandCursor : Qt::CrossCursor);
                return;
            }
            bool rightEdge = false;
            const int hit = (pos.x() >= keyW && pos.y() >= kRulerH && pos.y() < velTop)
                                ? noteAtPoint(pos, rightEdge)
                                : -1;
            if (hit >= 0 && rightEdge && !isDrum) setCursor(Qt::SizeHorCursor);
            else if (hit >= 0) setCursor(Qt::OpenHandCursor);
            else setCursor(drawToolMode_ ? Qt::CrossCursor : Qt::ArrowCursor);
            return;
        }

        if (dragMode_ == DragMode::PanView) {
            const int gridW = std::max(40, width() - keyW);
            const double dBeats =
                -((pos.x() - dragStartPos_.x()) / static_cast<double>(gridW)) * visibleBeats();
            scrollBeat_ = panAnchorScrollBeat_ + dBeats;
            clampScroll();
            const int dRows = -(pos.y() - dragStartPos_.y()) / std::max(8, rowH_);
            const int visRows = std::max(1, (velTop - kRulerH) / std::max(8, rowH_));
            topRowIdx_ = std::clamp(panAnchorTopRow_ + dRows, 0,
                                    std::max(0, static_cast<int>(rows_.size()) - visRows));
            update();
            return;
        }

        if (dragMode_ == DragMode::OverviewScroll) {
            applyOverviewScrollAtX(pos.x());
            return;
        }

        if (dragMode_ == DragMode::RulerScrub) {
            if (onSeekBeatRequested) onSeekBeatRequested(beatAtX(pos.x()));
            return;
        }

        if (dragMode_ == DragMode::KeyAudition) {
            const int pitch = pitchAtY(pos.y());
            if (pitch >= 0 && pitch != auditionPitch_) {
                if (auditionPitch_ >= 0 && onAudition) onAudition(auditionPitch_, 0.0f, false);
                auditionPitch_ = pitch;
                if (onAudition) onAudition(pitch, 0.88f, true);
                update();
            }
            return;
        }

        if (dragMode_ == DragMode::DrumPaint) {
            paintDrumStepAtPoint(pos);
            return;
        }

        if (dragMode_ == DragMode::VelocitySweep) {
            applyLaneValueAtPoint(pos);
            return;
        }

        if (dragMode_ == DragMode::LaneRamp) {
            dragCurPos_ = pos;
            applyLaneRamp(dragStartPos_, dragCurPos_);
            return;
        }

        if (dragMode_ == DragMode::MoveEnvelopePoint) {
            updateEnvelopePointFromPos(pos, e->modifiers());
            return;
        }

        if (dragMode_ == DragMode::PendingDraw) {
            if ((pos - dragStartPos_).manhattanLength() >= QApplication::startDragDistance()) {
                dragMode_ = DragMode::Marquee;
                dragCurPos_ = pos;
                updateMarqueeSelection();
                update();
            }
            return;
        }

        if (dragMode_ == DragMode::Marquee) {
            dragCurPos_ = pos;
            updateMarqueeSelection();
            update();
            return;
        }

        if (dragMode_ == DragMode::MoveNotes) {
            const double step = gridStepBeats();
            const double dBeatRaw = beatAtX(pos.x()) - dragAnchorBeat_;
            const double dBeat = (e->modifiers() & Qt::AltModifier) && !(e->modifiers() & Qt::ShiftModifier)
                                     ? std::round(dBeatRaw / step) * step
                                     : std::round(dBeatRaw / step) * step;
            const int curPitch = pitchAtY(pos.y());
            // Lock vertical row on Drum Grid unless Ctrl is held so hits don't slip to wrong drum!
            int dPitch = 0;
            if (!isDrum || (e->modifiers() & Qt::ControlModifier)) {
                dPitch = (curPitch >= 0 && dragAnchorPitch_ >= 0) ? (curPitch - dragAnchorPitch_) : 0;
            }

            workingData_.notes = origDragNotes_;
            for (size_t idx : selection_) {
                if (idx >= workingData_.notes.size()) continue;
                auto& n = workingData_.notes[idx];
                n.start = std::clamp(
                    n.start + dBeat, 0.0,
                    std::max(0.0, static_cast<double>(workingData_.length_beats) - step * 0.25));
                int targetPitch = std::clamp(n.pitch + dPitch, 0, 127);
                if (!isDrum && workingData_.scale_enabled && workingData_.fold_scale) {
                    targetPitch = core::snapPitchToMidiClipScale(
                        targetPitch, workingData_.scale_root, workingData_.scale_mode);
                }
                n.pitch = targetPitch;
            }
            if (dPitch != 0 && dragNoteIdx_ >= 0 &&
                static_cast<size_t>(dragNoteIdx_) < workingData_.notes.size()) {
                const int newP = workingData_.notes[static_cast<size_t>(dragNoteIdx_)].pitch;
                if (newP != auditionPitch_) {
                    if (auditionPitch_ >= 0 && onAudition) onAudition(auditionPitch_, 0.0f, false);
                    auditionPitch_ = newP;
                    if (onAudition) onAudition(newP, 0.82f, true);
                }
            }
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
            return;
        }

        if (dragMode_ == DragMode::ResizeNote && dragNoteIdx_ >= 0 &&
            static_cast<size_t>(dragNoteIdx_) < origDragNotes_.size()) {
            const double step = gridStepBeats();
            const double curBeat = beatAtX(pos.x());
            workingData_.notes = origDragNotes_;
            auto& n = workingData_.notes[static_cast<size_t>(dragNoteIdx_)];
            double newEnd = (e->modifiers() & Qt::AltModifier)
                                ? curBeat
                                : std::ceil(curBeat / step) * step;
            newEnd = std::clamp(newEnd,
                                n.start + ((e->modifiers() & Qt::AltModifier) ? 0.0625 : step),
                                static_cast<double>(workingData_.length_beats));
            n.length = std::max(0.03125, newEnd - n.start);
            lastNoteLengthBeats_ = n.length;
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
        }
    }

    void mouseReleaseEvent(QMouseEvent*) override {
        if (dragMode_ == DragMode::PendingDraw) {
            const QPoint clickPos = dragStartPos_;
            const Qt::KeyboardModifiers clickMods = dragModifiers_;
            dragMode_ = DragMode::None;
            placeNewNoteAtPoint(clickPos, clickMods, true);
            if (auditionPitch_ >= 0) {
                if (onAudition) onAudition(auditionPitch_, 0.0f, false);
                auditionPitch_ = -1;
            }
            update();
            return;
        }
        if (dragMode_ == DragMode::MoveEnvelopePoint) {
            if (envelopeDragDirty_ && onNotesEdited) onNotesEdited(workingData_, true);
            dragMode_ = DragMode::None;
            dragEnvelopePoint_ = -1;
            envelopeDragDirty_ = false;
            if (auditionPitch_ >= 0) {
                if (onAudition) onAudition(auditionPitch_, 0.0f, false);
                auditionPitch_ = -1;
            }
            update();
            return;
        }
        if (auditionPitch_ >= 0) {
            if (onAudition) onAudition(auditionPitch_, 0.0f, false);
            auditionPitch_ = -1;
        }
        if (dragMode_ == DragMode::MoveNotes || dragMode_ == DragMode::ResizeNote ||
            dragMode_ == DragMode::VelocitySweep || dragMode_ == DragMode::LaneRamp ||
            dragMode_ == DragMode::DrumPaint) {
            deoverlapAndPreserveSelection(workingData_);
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, true);
        }
        if (dragMode_ == DragMode::PanView) setCursor(Qt::ArrowCursor);
        dragMode_ = DragMode::None;
        dragNoteIdx_ = -1;
        lastPaintedDrumPitch_ = -1;
        lastPaintedDrumStep_ = -1;
        update();
    }

    void wheelEvent(QWheelEvent* e) override {
        if (!hasClip_) return;
        const int delta = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
        const int keyW = keyColumnWidth();
        const int gridW = std::max(40, width() - keyW);
        const QPoint pos = e->position().toPoint();
        const double anchorNorm =
            std::clamp((pos.x() - keyW) / static_cast<double>(gridW), 0.0, 1.0);

        // Horizontal Zoom: Wheel over Beat Ruler, or Alt+Wheel, or Ctrl+Shift+Wheel
        if (pos.y() < kRulerH || (e->modifiers() & Qt::AltModifier) ||
            ((e->modifiers() & Qt::ControlModifier) && (e->modifiers() & Qt::ShiftModifier))) {
            zoomHorizontalBy(delta > 0 ? 1.25 : 0.80, anchorNorm);
            e->accept();
            return;
        }

        // Horizontal Pan/Scroll: Shift+Wheel
        if (e->modifiers() & Qt::ShiftModifier) {
            scrollBeat_ += (delta > 0 ? -0.20 : 0.20) * visibleBeats();
            clampScroll();
            update();
            e->accept();
            return;
        }

        // Vertical Row Zoom: Ctrl+Wheel
        if (e->modifiers() & Qt::ControlModifier) {
            rowH_ = std::clamp(rowH_ + (delta > 0 ? 2 : -2), 9, 28);
            update();
            e->accept();
            return;
        }

        // Default: Vertical Pitch Scroll
        const int step = (delta > 0) ? -3 : 3;
        const int visRows =
            std::max(1, (height() - kRulerH - kVelLaneH) / std::max(8, rowH_));
        topRowIdx_ = std::clamp(topRowIdx_ + step, 0,
                                std::max(0, static_cast<int>(rows_.size()) - visRows));
        update();
        e->accept();
    }

    void keyPressEvent(QKeyEvent* e) override {
        if (!hasClip_) return;
        const auto mods = e->modifiers();

        // Space: Play / Stop MIDI Clip
        if (e->key() == Qt::Key_Space && !(mods & Qt::ControlModifier)) {
            if (onTogglePlayRequested) onTogglePlayRequested();
            e->accept();
            return;
        }

        // Envelope Synth Macros edit mode owns the keyboard while active so note shortcuts
        // never modify notes by accident: Esc exits, Delete removes the selected keyframe.
        if (envelopeEditActive_) {
            if (e->key() == Qt::Key_Escape) {
                if (onExitEnvelopeRequested) onExitEnvelopeRequested();
                else {
                    envelopeEditActive_ = false;
                    update();
                }
                e->accept();
                return;
            }
            if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) &&
                selectedEnvelopePoint_ >= 0) {
                core::MidiClipData next = shownData_;
                if (core::MidiMacroEnvelope* env =
                        core::findMidiMacroEnvelope(next, envelopeTargetKey_)) {
                    if (selectedEnvelopePoint_ < static_cast<int>(env->keyframes.size()))
                        env->keyframes.erase(env->keyframes.begin() + selectedEnvelopePoint_);
                    if (env->keyframes.empty()) {
                        next.synth_macro_envelopes.erase(
                            std::remove_if(next.synth_macro_envelopes.begin(),
                                           next.synth_macro_envelopes.end(),
                                           [this](const core::MidiMacroEnvelope& en) {
                                               return en.key == envelopeTargetKey_;
                                           }),
                            next.synth_macro_envelopes.end());
                    }
                }
                selectedEnvelopePoint_ = -1;
                if (onNotesEdited) onNotesEdited(next, true);
                e->accept();
                return;
            }
            e->accept();
            return;
        }

        // B: Toggle Draw (Pencil) vs Select (Pointer) tool
        if (e->key() == Qt::Key_B && mods == Qt::NoModifier) {
            drawToolMode_ = !drawToolMode_;
            if (onDrawModeChanged) onDrawModeChanged(drawToolMode_);
            update();
            e->accept();
            return;
        }

        // Delete / Backspace
        if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !selection_.empty()) {
            core::MidiClipData next = shownData_;
            std::vector<core::MidiClipNote> kept;
            kept.reserve(next.notes.size());
            for (size_t i = 0; i < next.notes.size(); ++i) {
                if (!selection_.count(i)) kept.push_back(next.notes[i]);
            }
            next.notes = std::move(kept);
            selection_.clear();
            if (onSelectionChanged) onSelectionChanged();
            if (onNotesEdited) onNotesEdited(next, true);
            e->accept();
            return;
        }

        // Ctrl+A: Select All
        if (e->key() == Qt::Key_A && (mods & Qt::ControlModifier)) {
            selection_.clear();
            for (size_t i = 0; i < shownData_.notes.size(); ++i) selection_.insert(i);
            if (onSelectionChanged) onSelectionChanged();
            update();
            e->accept();
            return;
        }

        // Ctrl+C / Ctrl+X: Copy / Cut Selected Notes
        if ((e->key() == Qt::Key_C || e->key() == Qt::Key_X) && (mods & Qt::ControlModifier) &&
            !selection_.empty()) {
            clipboardNotes_.clear();
            double minBeat = std::numeric_limits<double>::max();
            for (size_t idx : selection_) {
                if (idx < shownData_.notes.size())
                    minBeat = std::min(minBeat, shownData_.notes[idx].start);
            }
            for (size_t idx : selection_) {
                if (idx < shownData_.notes.size()) {
                    core::MidiClipNote rel = shownData_.notes[idx];
                    rel.start -= minBeat;
                    clipboardNotes_.push_back(rel);
                }
            }
            clipboardSpanBeats_ = computePhraseSpan(clipboardNotes_);
            if (e->key() == Qt::Key_X) {
                core::MidiClipData next = shownData_;
                std::vector<core::MidiClipNote> kept;
                for (size_t i = 0; i < next.notes.size(); ++i)
                    if (!selection_.count(i)) kept.push_back(next.notes[i]);
                next.notes = std::move(kept);
                selection_.clear();
                if (onSelectionChanged) onSelectionChanged();
                if (onNotesEdited) onNotesEdited(next, true);
            }
            e->accept();
            return;
        }

        // Ctrl+V: Paste Clipboard Notes
        if (e->key() == Qt::Key_V && (mods & Qt::ControlModifier) && !clipboardNotes_.empty()) {
            const double loopLen = std::max(1.0, static_cast<double>(shownData_.length_beats));
            double insertBeat = 0.0;
            if (!selection_.empty()) {
                for (size_t idx : selection_) {
                    if (idx < shownData_.notes.size()) {
                        insertBeat = std::max(
                            insertBeat, shownData_.notes[idx].start + shownData_.notes[idx].length);
                    }
                }
                const double step = gridStepBeats();
                insertBeat = std::ceil((insertBeat - 1e-6) / step) * step;
            } else if (playheadActive_) {
                const double step = gridStepBeats();
                insertBeat = std::floor(std::fmod(playheadBeat_, loopLen) / step) * step;
            } else {
                insertBeat = scrollBeat_;
            }
            if (insertBeat >= loopLen - 1e-4) insertBeat = 0.0;

            core::MidiClipData next = shownData_;
            selection_.clear();
            for (const auto& cn : clipboardNotes_) {
                core::MidiClipNote placed = cn;
                placed.start += insertBeat;
                if (placed.start >= loopLen - 1e-4) continue;
                placed.length = std::min(placed.length, loopLen - placed.start);
                selection_.insert(next.notes.size());
                next.notes.push_back(placed);
            }
            deoverlapAndPreserveSelection(next);
            if (onSelectionChanged) onSelectionChanged();
            if (onNotesEdited) onNotesEdited(next, true);
            e->accept();
            return;
        }

        // Ctrl+D: Ableton/FL/Bitwig Duplicate Selected Notes (or all notes if none selected)
        if (e->key() == Qt::Key_D && (mods & Qt::ControlModifier) && !shownData_.notes.empty()) {
            std::vector<size_t> srcIdx = selectedIndices();
            if (srcIdx.empty()) {
                for (size_t i = 0; i < shownData_.notes.size(); ++i) srcIdx.push_back(i);
            }
            double minStart = std::numeric_limits<double>::max();
            double maxEnd = 0.0;
            std::vector<core::MidiClipNote> subset;
            for (size_t i : srcIdx) {
                if (i >= shownData_.notes.size()) continue;
                const auto& n = shownData_.notes[i];
                minStart = std::min(minStart, n.start);
                maxEnd = std::max(maxEnd, n.start + n.length);
                subset.push_back(n);
            }
            if (!subset.empty()) {
                // Snap phrase span up to musical grid/beat boundary (1/4, 1/2, 1, 2, 4 beats)
                const double rawSpan = std::max(gridStepBeats(), maxEnd - minStart);
                double phraseSpan = gridStepBeats();
                for (double cand : {0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0}) {
                    if (cand >= rawSpan - 1e-5) {
                        phraseSpan = cand;
                        break;
                    }
                }
                core::MidiClipData next = shownData_;
                const double loopLen = std::max(1.0, static_cast<double>(next.length_beats));
                // If duplicating past clip end and clip <= 32 beats, auto-extend clip length!
                if (minStart + phraseSpan >= loopLen - 1e-4 && loopLen * 2.0 <= 64.0) {
                    next.length_beats = static_cast<float>(loopLen * 2.0);
                }
                const double targetLoop = std::max(1.0, static_cast<double>(next.length_beats));
                selection_.clear();
                for (const auto& n : subset) {
                    core::MidiClipNote dup = n;
                    dup.start += phraseSpan;
                    if (dup.start >= targetLoop - 1e-4) continue;
                    dup.length = std::min(dup.length, targetLoop - dup.start);
                    selection_.insert(next.notes.size());
                    next.notes.push_back(dup);
                }
                deoverlapAndPreserveSelection(next);
                if (onSelectionChanged) onSelectionChanged();
                if (onNotesEdited) onNotesEdited(next, true);
            }
            e->accept();
            return;
        }

        // Arrow Keys: Nudge Left/Right & Transpose Up/Down (Shift+Up/Down = ±1 Octave!)
        if (!selection_.empty() &&
            (e->key() == Qt::Key_Left || e->key() == Qt::Key_Right ||
             e->key() == Qt::Key_Up || e->key() == Qt::Key_Down)) {
            core::MidiClipData next = shownData_;
            const double step = gridStepBeats() * ((mods & Qt::AltModifier) ? 0.25 : 1.0);
            const double loopLen = std::max(1.0, static_cast<double>(next.length_beats));
            const int dSemi = (e->key() == Qt::Key_Up)     ? ((mods & Qt::ShiftModifier) ? 12 : 1)
                              : (e->key() == Qt::Key_Down) ? ((mods & Qt::ShiftModifier) ? -12 : -1)
                                                           : 0;
            const double dBeat = (e->key() == Qt::Key_Right)  ? step
                                 : (e->key() == Qt::Key_Left) ? -step
                                                              : 0.0;

            for (size_t idx : selection_) {
                if (idx >= next.notes.size()) continue;
                auto& n = next.notes[idx];
                if (dBeat != 0.0) {
                    n.start = std::clamp(n.start + dBeat, 0.0, std::max(0.0, loopLen - 0.03125));
                    n.length = std::min(n.length, loopLen - n.start);
                }
                if (dSemi != 0) {
                    n.pitch = std::clamp(n.pitch + dSemi, 0, 127);
                }
            }
            deoverlapAndPreserveSelection(next);
            if (onSelectionChanged) onSelectionChanged();
            if (onNotesEdited) onNotesEdited(next, true);
            e->accept();
            return;
        }

        QWidget::keyPressEvent(e);
    }

private:
    static constexpr int kRulerH = 22;
    static constexpr int kVelLaneH = 40;

    enum class DragMode {
        None,
        PendingDraw,
        KeyAudition,
        MoveNotes,
        ResizeNote,
        VelocitySweep,
        LaneRamp,
        MoveEnvelopePoint,
        Marquee,
        DrumPaint,
        RulerScrub,
        OverviewScroll,
        PanView
    };

    int keyColumnWidth() const { return (shownData_.view_mode == 1) ? 104 : 46; }

    double visibleBeats() const {
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        return loopBeats / std::clamp(zoomX_, 1.0, 16.0);
    }

    void clampScroll() {
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double maxScroll = std::max(0.0, loopBeats - visibleBeats());
        scrollBeat_ = std::clamp(scrollBeat_, 0.0, maxScroll);
    }

    int beatToX(double beat) const {
        const int keyW = keyColumnWidth();
        const int gridW = std::max(40, width() - keyW);
        const double vis = std::max(0.125, visibleBeats());
        return keyW + static_cast<int>(std::lround(((beat - scrollBeat_) / vis) * gridW));
    }

    double beatAtX(int x) const {
        const int keyW = keyColumnWidth();
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double raw =
            scrollBeat_ + ((x - keyW) / static_cast<double>(gridW)) * visibleBeats();
        return std::clamp(raw, 0.0, loopBeats);
    }

    void applyOverviewScrollAtX(int x) {
        const int keyW = keyColumnWidth();
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double vis = visibleBeats();
        const double centerBeat =
            std::clamp((x - keyW) / static_cast<double>(gridW), 0.0, 1.0) * loopBeats;
        scrollBeat_ = std::clamp(centerBeat - vis * 0.5, 0.0, std::max(0.0, loopBeats - vis));
        update();
    }

    double gridStepBeats() const {
        const int div = std::max(1, shownData_.grid_division);
        return 1.0 / static_cast<double>(div);
    }

    static double computePhraseSpan(const std::vector<core::MidiClipNote>& notes) {
        double maxEnd = 0.25;
        for (const auto& n : notes) maxEnd = std::max(maxEnd, n.start + n.length);
        return maxEnd;
    }

    /// Runs `deoverlapMidiClipNotes` while preserving `selection_` across `std::sort` reordering!
    void deoverlapAndPreserveSelection(core::MidiClipData& data) {
        struct NoteIdentity {
            int pitch = 0;
            double start = 0.0;
        };
        std::vector<NoteIdentity> selectedIds;
        selectedIds.reserve(selection_.size());
        for (size_t idx : selection_) {
            if (idx < data.notes.size()) {
                selectedIds.push_back({data.notes[idx].pitch, data.notes[idx].start});
            }
        }
        data.notes = core::deoverlapMidiClipNotes(data.notes, data.length_beats);
        selection_.clear();
        for (const auto& id : selectedIds) {
            for (size_t i = 0; i < data.notes.size(); ++i) {
                if (data.notes[i].pitch == id.pitch &&
                    std::fabs(data.notes[i].start - id.start) < 1.5e-3) {
                    selection_.insert(i);
                    break;
                }
            }
        }
    }

    int envelopeAreaTop() const { return kRulerH + 6; }
    int envelopeAreaBottom() const {
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        return std::max(envelopeAreaTop() + 1, velTop - 6);
    }
    int envelopeYForNorm(float norm) const {
        const int top = envelopeAreaTop();
        const int bottom = envelopeAreaBottom();
        const float n = std::clamp(norm, 0.0f, 1.0f);
        return bottom - static_cast<int>(std::lround(n * static_cast<float>(bottom - top)));
    }
    float envelopeNormAtY(int y) const {
        const int top = envelopeAreaTop();
        const int bottom = envelopeAreaBottom();
        const float span = static_cast<float>(std::max(1, bottom - top));
        return std::clamp(1.0f - static_cast<float>(y - top) / span, 0.0f, 1.0f);
    }
    QString envelopeValueText(float norm) const {
        const float real = core::midiMacroNormToReal(envelopeBinding_, norm);
        if (envelopeBinding_.integer)
            return QString::number(static_cast<int>(std::lround(real)));
        if (real >= 100.0f)
            return QString::number(static_cast<int>(std::lround(real)));
        return QString::number(real, 'f', 2);
    }
    int envelopePointAt(const QPoint& pos) const {
        if (!envelopeEditActive_ || envelopeTargetKey_.empty()) return -1;
        const core::MidiMacroEnvelope* env =
            core::findMidiMacroEnvelope(shownData_, envelopeTargetKey_);
        if (!env) return -1;
        const int gridLeft = keyColumnWidth();
        if (pos.x() < gridLeft || pos.y() < kRulerH) return -1;
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        if (pos.y() >= velTop) return -1;
        int best = -1;
        int bestDist2 = 9 * 9;
        for (size_t k = 0; k < env->keyframes.size(); ++k) {
            const auto& kf = env->keyframes[k];
            const int px = beatToX(kf.beat);
            const int py = envelopeYForNorm(kf.value);
            const int dx = pos.x() - px;
            const int dy = pos.y() - py;
            const int d2 = dx * dx + dy * dy;
            if (d2 <= bestDist2) {
                bestDist2 = d2;
                best = static_cast<int>(k);
            }
        }
        return best;
    }
    void updateEnvelopePointFromPos(const QPoint& pos, Qt::KeyboardModifiers mods) {
        if (dragEnvelopePoint_ < 0 || envelopeTargetKey_.empty()) return;
        core::MidiMacroEnvelope* env =
            core::findMidiMacroEnvelope(workingData_, envelopeTargetKey_);
        if (!env || dragEnvelopePoint_ >= static_cast<int>(env->keyframes.size())) return;
        double beat = beatAtX(pos.x());
        if (!(mods & Qt::AltModifier)) {
            const double step = gridStepBeats();
            beat = std::round(beat / step) * step;
        }
        beat = std::clamp(beat, 0.0, static_cast<double>(workingData_.length_beats));
        const float value = envelopeNormAtY(pos.y());
        core::MidiMacroKeyframe moved;
        moved.beat = beat;
        moved.value = value;
        std::vector<core::MidiMacroKeyframe> pts;
        pts.reserve(env->keyframes.size());
        for (int k = 0; k < static_cast<int>(env->keyframes.size()); ++k) {
            if (k == dragEnvelopePoint_) continue;
            if (std::fabs(env->keyframes[k].beat - beat) < 1e-4) continue;
            pts.push_back(env->keyframes[k]);
        }
        pts.push_back(moved);
        env->keyframes = std::move(pts);
        core::normalizeMidiMacroEnvelope(*env, workingData_.length_beats);
        for (size_t k = 0; k < env->keyframes.size(); ++k) {
            if (std::fabs(env->keyframes[k].beat - moved.beat) < 1e-4) {
                dragEnvelopePoint_ = static_cast<int>(k);
                break;
            }
        }
        selectedEnvelopePoint_ = dragEnvelopePoint_;
        envelopeDragDirty_ = true;
        shownData_ = workingData_;
        if (onNotesEdited) onNotesEdited(workingData_, false);
        update();
    }

    void placeNewNoteAtPoint(const QPoint& pos, Qt::KeyboardModifiers mods, bool commitImmediately) {
        const bool isDrum = (shownData_.view_mode == 1);
        const int pitch = pitchAtY(pos.y());
        if (pitch < 0) return;
        const double step = gridStepBeats();
        const double rawBeat = beatAtX(pos.x());
        const double snappedStart =
            (mods & Qt::AltModifier) ? std::max(0.0, rawBeat)
                                     : std::max(0.0, std::floor(rawBeat / step) * step);
        if (snappedStart >= shownData_.length_beats - 1e-5) return;

        workingData_ = shownData_;
        core::MidiClipNote created;
        created.pitch = pitch;
        created.start = snappedStart;
        const double defaultLen =
            isDrum ? step : std::clamp(lastNoteLengthBeats_, step * 0.5,
                                       std::max(step, static_cast<double>(shownData_.length_beats) - snappedStart));
        created.length = defaultLen;
        created.velocity = (mods & Qt::ControlModifier) ? 1.0f : 0.82f;
        workingData_.notes.push_back(created);
        workingData_.notes =
            core::deoverlapMidiClipNotes(workingData_.notes, workingData_.length_beats);

        selection_.clear();
        int newIdx = -1;
        for (size_t i = 0; i < workingData_.notes.size(); ++i) {
            if (workingData_.notes[i].pitch == pitch &&
                std::fabs(workingData_.notes[i].start - snappedStart) < 1e-4) {
                newIdx = static_cast<int>(i);
                selection_.insert(i);
                break;
            }
        }
        if (onSelectionChanged) onSelectionChanged();
        origDragNotes_ = workingData_.notes;
        dragNoteIdx_ = newIdx;
        if (commitImmediately) {
            dragMode_ = DragMode::None;
        } else if (isDrum) {
            dragMode_ = DragMode::DrumPaint;
            lastPaintedDrumPitch_ = pitch;
            lastPaintedDrumStep_ = static_cast<int>(std::lround(snappedStart / step));
        } else {
            dragMode_ = (newIdx >= 0) ? DragMode::ResizeNote : DragMode::None;
        }
        if (onAudition) {
            auditionPitch_ = pitch;
            onAudition(pitch, created.velocity, true);
        }
        shownData_ = workingData_;
        if (onNotesEdited) onNotesEdited(workingData_, dragMode_ == DragMode::None);
        update();
    }

    void paintDrumStepAtPoint(const QPoint& pos) {
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        if (pos.x() < keyColumnWidth() || pos.y() < kRulerH || pos.y() >= velTop) return;
        const int pitch = pitchAtY(pos.y());
        if (pitch < 0) return;
        const double step = gridStepBeats();
        const double snappedStart = std::max(0.0, std::floor(beatAtX(pos.x()) / step) * step);
        if (snappedStart >= workingData_.length_beats - 1e-5) return;
        const int stepIdx = static_cast<int>(std::lround(snappedStart / step));
        if (pitch == lastPaintedDrumPitch_ && stepIdx == lastPaintedDrumStep_) return;

        lastPaintedDrumPitch_ = pitch;
        lastPaintedDrumStep_ = stepIdx;
        for (const auto& n : workingData_.notes) {
            if (n.pitch == pitch && std::fabs(n.start - snappedStart) < 1e-3) return;
        }
        core::MidiClipNote created;
        created.pitch = pitch;
        created.start = snappedStart;
        created.length = step;
        created.velocity = 0.82f;
        workingData_.notes.push_back(created);
        shownData_ = workingData_;
        if (onAudition) onAudition(pitch, 0.82f, true);
        if (onNotesEdited) onNotesEdited(workingData_, false);
        update();
    }

    void rebuildPitchRows() {
        rows_.clear();
        pitchToRow_.fill(-1);
        if (shownData_.view_mode == 1) {
            std::array<bool, 128> seen{};
            for (auto it = drumVoices_.rbegin(); it != drumVoices_.rend(); ++it) {
                if (it->note < 0 || it->note >= 128 || seen[static_cast<size_t>(it->note)]) continue;
                seen[static_cast<size_t>(it->note)] = true;
                rows_.push_back(it->note);
            }
            for (const auto& n : shownData_.notes) {
                if (n.pitch < 0 || n.pitch >= 128 || seen[static_cast<size_t>(n.pitch)]) continue;
                seen[static_cast<size_t>(n.pitch)] = true;
                rows_.push_back(n.pitch);
            }
            rowH_ = std::clamp(rowH_, 15, 24);
        } else {
            std::array<bool, 128> occupied{};
            if (shownData_.fold_scale && shownData_.scale_enabled) {
                for (const auto& n : shownData_.notes) {
                    if (n.pitch >= 0 && n.pitch < 128)
                        occupied[static_cast<size_t>(n.pitch)] = true;
                }
            }
            for (int pt = 108; pt >= 21; --pt) {
                if (shownData_.fold_scale && shownData_.scale_enabled) {
                    if (!core::isPitchInMidiClipScale(pt, shownData_.scale_root,
                                                      shownData_.scale_mode) &&
                        !occupied[static_cast<size_t>(pt)]) {
                        continue;
                    }
                }
                rows_.push_back(pt);
            }
            if (rows_.empty()) rows_.push_back(60);
        }
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            const int pitch = rows_[static_cast<size_t>(i)];
            if (pitch >= 0 && pitch < 128) pitchToRow_[static_cast<size_t>(pitch)] = i;
        }
    }

    static uint64_t ghostNoteKey(const core::MidiClipNote& n) {
        uint64_t h = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) {
            h ^= v;
            h *= 1099511628211ULL;
        };
        mix(static_cast<uint64_t>(n.pitch & 0x7F));
        mix(static_cast<uint64_t>(std::llround(static_cast<double>(n.start) * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(static_cast<double>(n.length) * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(static_cast<double>(n.velocity) / 0.02)));
        return h;
    }

    void computeGhostMask() {
        ghostMask_.assign(shownData_.notes.size(), false);
        if (!previewActive_) return;
        std::unordered_set<uint64_t> baseKeys;
        baseKeys.reserve(baseData_.notes.size() * 2 + 1);
        for (const auto& orig : baseData_.notes) baseKeys.insert(ghostNoteKey(orig));
        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            ghostMask_[i] = baseKeys.count(ghostNoteKey(shownData_.notes[i])) == 0;
        }
    }

    QString drumLabelForPitch(int pitch) const {
        for (const auto& dv : drumVoices_) {
            if (dv.note == pitch) {
                return QStringLiteral("%1 · %2")
                    .arg(pitch)
                    .arg(QString::fromStdString(dv.name));
            }
        }
        const int pc = ((pitch % 12) + 12) % 12;
        return QStringLiteral("%1 (%2%3)")
            .arg(pitch)
            .arg(QLatin1String(core::midiClipKeyName(pc)))
            .arg((pitch / 12) - 1);
    }

    int rowIndexOfPitch(int pitch) const {
        if (pitch < 0 || pitch >= 128) return -1;
        return pitchToRow_[static_cast<size_t>(pitch)];
    }

    int pitchAtY(int y) const {
        const int rIdx = topRowIdx_ + (y - kRulerH) / std::max(1, rowH_);
        if (rIdx < 0 || rIdx >= static_cast<int>(rows_.size())) return -1;
        return rows_[static_cast<size_t>(rIdx)];
    }

    int noteAtPoint(const QPoint& pos, bool& outRightEdge) const {
        outRightEdge = false;
        const bool isDrum = (shownData_.view_mode == 1);
        for (int i = static_cast<int>(shownData_.notes.size()) - 1; i >= 0; --i) {
            const auto& n = shownData_.notes[static_cast<size_t>(i)];
            const int rIdx = rowIndexOfPitch(n.pitch);
            if (rIdx < 0) continue;
            const int ny = kRulerH + (rIdx - topRowIdx_) * rowH_;
            if (pos.y() < ny || pos.y() >= ny + rowH_) continue;
            const int x0 = beatToX(n.start);
            const int x1 = beatToX(n.start + n.length);
            const int nw = std::max(isDrum ? 8 : 6, x1 - x0);
            if (pos.x() >= x0 && pos.x() <= x0 + nw) {
                outRightEdge = (nw >= 10 && pos.x() >= x0 + nw - 6);
                return i;
            }
        }
        return -1;
    }

    float laneValueAtY(int y) const {
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        const int velAreaH = std::max(10, height() - velTop - 6);
        const float minVal = laneChanceMode_ ? 0.0f : 0.05f;
        return std::clamp(
            1.0f - static_cast<float>(y - (velTop + 3)) / static_cast<float>(velAreaH),
            minVal, 1.0f);
    }

    void applyLaneValueAtPoint(const QPoint& pos) {
        const float targetVal = laneValueAtY(pos.y());
        bool touched = false;

        if (!selection_.empty()) {
            // When notes are selected, only sculpt selected notes near cursor X!
            int bestIdx = -1;
            int bestDistPx = 14;
            for (size_t i : selection_) {
                if (i >= workingData_.notes.size()) continue;
                const int sx = beatToX(workingData_.notes[i].start) + 2;
                const int d = std::abs(pos.x() - sx);
                if (d <= bestDistPx) {
                    bestDistPx = d;
                    bestIdx = static_cast<int>(i);
                }
            }
            if (bestIdx >= 0) {
                auto& n = workingData_.notes[static_cast<size_t>(bestIdx)];
                if (laneChanceMode_) n.chance = targetVal;
                else n.velocity = targetVal;
                touched = true;
            }
        } else {
            // No selection: pick the SINGLE closest note stalk in pixel space so chord notes don't all get flattened unless intended!
            int bestIdx = -1;
            int bestDistPx = 12;
            for (size_t i = 0; i < workingData_.notes.size(); ++i) {
                const int sx = beatToX(workingData_.notes[i].start) + 2;
                const int d = std::abs(pos.x() - sx);
                if (d <= bestDistPx) {
                    bestDistPx = d;
                    bestIdx = static_cast<int>(i);
                }
            }
            if (bestIdx >= 0) {
                auto& n = workingData_.notes[static_cast<size_t>(bestIdx)];
                if (laneChanceMode_) n.chance = targetVal;
                else n.velocity = targetVal;
                touched = true;
            }
        }

        if (touched) {
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
        }
    }

    void applyLaneRamp(const QPoint& p0, const QPoint& p1) {
        const double bA = beatAtX(p0.x());
        const double bB = beatAtX(p1.x());
        const float vA = laneValueAtY(p0.y());
        const float vB = laneValueAtY(p1.y());
        const double lo = std::min(bA, bB) - 0.02;
        const double hi = std::max(bA, bB) + 0.02;
        const double span = bB - bA;

        bool touched = false;
        for (size_t i = 0; i < workingData_.notes.size(); ++i) {
            if (!selection_.empty() && !selection_.count(i)) continue;
            auto& n = workingData_.notes[i];
            if (n.start < lo || n.start > hi) continue;
            const float t = (std::fabs(span) < 1e-4)
                                ? 1.0f
                                : std::clamp(static_cast<float>((n.start - bA) / span), 0.0f, 1.0f);
            const float val = vA + (vB - vA) * t;
            if (laneChanceMode_) n.chance = val;
            else n.velocity = val;
            touched = true;
        }
        if (touched) {
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
        }
        update();
    }

    void updateMarqueeSelection() {
        selection_.clear();
        const QRect box = QRect(dragStartPos_, dragCurPos_).normalized();
        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            const auto& n = shownData_.notes[i];
            const int rIdx = rowIndexOfPitch(n.pitch);
            if (rIdx < 0) continue;
            const int ny = kRulerH + (rIdx - topRowIdx_) * rowH_;
            const int x0 = beatToX(n.start);
            const int x1 = beatToX(n.start + n.length);
            const QRect nRect(x0, ny, std::max(5, x1 - x0), rowH_);
            if (box.intersects(nRect)) selection_.insert(i);
        }
        if (onSelectionChanged) onSelectionChanged();
    }

    bool hasClip_ = false;
    bool drawToolMode_ = true;
    bool laneChanceMode_ = false;
    double zoomX_ = 1.0;
    double scrollBeat_ = 0.0;
    double lastNoteLengthBeats_ = 0.25;

    core::MidiClipData baseData_;
    core::MidiClipData shownData_;
    core::MidiClipData workingData_;
    std::vector<core::MidiClipNote> origDragNotes_;
    std::vector<core::MidiClipNote> clipboardNotes_;
    double clipboardSpanBeats_ = 1.0;
    std::vector<core::DrumPadVoice> drumVoices_;
    std::vector<int> rows_;
    std::array<int, 128> pitchToRow_{};
    std::vector<bool> ghostMask_;
    std::unordered_set<size_t> selection_;

    int rowH_ = 14;
    int topRowIdx_ = 34; // around C4
    double playheadBeat_ = 0.0;
    bool playheadActive_ = false;
    bool previewActive_ = false;

    bool envelopeEditActive_ = false;
    std::string envelopeTargetKey_;
    QString envelopeTargetLabel_;
    core::MidiMacroBinding envelopeBinding_{};
    float envelopeBaseNorm_ = 0.5f;
    int selectedEnvelopePoint_ = -1;
    int dragEnvelopePoint_ = -1;
    bool envelopeDragDirty_ = false;

    DragMode dragMode_ = DragMode::None;
    int dragNoteIdx_ = -1;
    double dragAnchorBeat_ = 0.0;
    int dragAnchorPitch_ = 60;
    double panAnchorScrollBeat_ = 0.0;
    int panAnchorTopRow_ = 0;
    int lastPaintedDrumPitch_ = -1;
    int lastPaintedDrumStep_ = -1;
    QPoint dragStartPos_;
    QPoint dragCurPos_;
    Qt::KeyboardModifiers dragModifiers_ = Qt::NoModifier;
    int auditionPitch_ = -1;
};

// ============================================================================
// MidiClipPanel Implementation
// ============================================================================

MidiClipPanel::MidiClipPanel(QWidget* parent) : QWidget(parent) {
    ui::applyStoredStyle(this, QStringLiteral(
        "QWidget{font-size:11px;color:#D8DEE6;}"
        "QComboBox{background:#1A1D22;border:1px solid #2F353F;border-radius:3px;padding:2px 6px;}"
        "QPushButton{background:#1E2228;border:1px solid #323843;border-radius:3px;padding:3px 7px;}"
        "QPushButton:hover{background:#272C34;}"
        "QPushButton:checked{background:#1E3C35;border:1px solid #80FFD2;color:#80FFD2;font-weight:600;}"
        "QPushButton#recBtn:checked{background:#47161A;border:1px solid #FF453A;color:#FF6961;font-weight:700;}"
        "QPushButton#primaryApply{background:#80FFD2;color:#0A0D10;border:none;font-weight:700;}"
        "QPushButton#primaryApply:disabled{background:#232830;color:#626A75;}"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 6);
    root->setSpacing(4);

    // --- 1. Top Track, DAW Transport & Clip Header Bar. Split into two rows: a single row of
    // ~25 controls forced a huge minimum panel width that locked the main window's width. ---
    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(4);
    auto* editBar = new QHBoxLayout();
    editBar->setSpacing(4);

    trackBadge_ = new QLabel(QStringLiteral("Layer 1"), this);
    ui::applyStoredStyle(trackBadge_, QStringLiteral(
        "background:#182422;color:#80FFD2;border:1px solid #2A4740;border-radius:3px;"
        "padding:2px 6px;font-weight:700;"));
    topBar->addWidget(trackBadge_);

    playStopBtn_ = new QPushButton(QStringLiteral("▶"), this);
    playStopBtn_->setCheckable(true);
    playStopBtn_->setFixedWidth(28);
    playStopBtn_->setToolTip(QStringLiteral("Play / Stop this MIDI Clip (Space)"));
    topBar->addWidget(playStopBtn_);

    recordBtn_ = new QPushButton(QStringLiteral("● Rec"), this);
    recordBtn_->setObjectName(QStringLiteral("recBtn"));
    recordBtn_->setCheckable(true);
    recordBtn_->setToolTip(QStringLiteral(
        "Live MIDI Overdub Record: records Hardware MIDI & Computer Keyboard notes into this clip"));
    topBar->addWidget(recordBtn_);

    compKeysBtn_ = new QPushButton(QStringLiteral("⌨ Keys"), this);
    compKeysBtn_->setCheckable(true);
    compKeysBtn_->setToolTip(QStringLiteral(
        "Computer MIDI Keyboard: play notes with A W S E D F T G Y H U J K (Z/X = Octave, C/V = Velocity)"));
    topBar->addWidget(compKeysBtn_);

    instCombo_ = new QComboBox(this);
    instCombo_->setMinimumWidth(142);
    instCombo_->setToolTip(QStringLiteral(
        "Layer / Track Sound Instrument (Built-in Synth, VST3/VST2, Node Instrument, or None)"));
    rebuildInstrumentCombo();
    topBar->addWidget(instCombo_);

    midiChanCombo_ = new QComboBox(this);
    midiChanCombo_->addItem(QStringLiteral("Omni"), 0);
    for (int ch = 1; ch <= 16; ++ch) {
        midiChanCombo_->addItem(QStringLiteral("Ch %1").arg(ch), ch);
    }
    midiChanCombo_->setToolTip(QStringLiteral("Hardware MIDI Input Channel for the Instrument"));
    midiChanCombo_->setVisible(false);
    topBar->addWidget(midiChanCombo_);

    midiOutCombo_ = new QComboBox(this);
    midiOutCombo_->setMinimumWidth(118);
    midiOutCombo_->setToolTip(QStringLiteral(
        "External MIDI Out (parallel): send MIDI Clip notes to hardware/loopback while the "
        "selected instrument still plays"));
    rebuildMidiOutCombo();
    topBar->addWidget(midiOutCombo_);

    midiOutChanCombo_ = new QComboBox(this);
    midiOutChanCombo_->addItem(QStringLiteral("Auto"), 0);
    for (int ch = 1; ch <= 16; ++ch) {
        midiOutChanCombo_->addItem(QStringLiteral("Ch %1").arg(ch), ch);
    }
    midiOutChanCombo_->setFixedWidth(72);
    midiOutChanCombo_->setToolTip(QStringLiteral(
        "External MIDI Out channel (Auto = Ch 1, or Ch 10 on Drum Grid)"));
    midiOutChanCombo_->setVisible(false);
    topBar->addWidget(midiOutChanCombo_);

    midiOutOffsetSpin_ = new QSpinBox(this);
    midiOutOffsetSpin_->setRange(-200, 200);
    midiOutOffsetSpin_->setSingleStep(1);
    midiOutOffsetSpin_->setSuffix(QStringLiteral(" ms"));
    midiOutOffsetSpin_->setFixedWidth(92);
    midiOutOffsetSpin_->setToolTip(QStringLiteral(
        "MIDI Out timing offset: positive delays external MIDI to match RONA audio output "
        "(use if external sounds early); negative sends earlier (use if external sounds late)"));
    midiOutOffsetSpin_->setVisible(false);
    topBar->addWidget(midiOutOffsetSpin_);

    vstBrowseBtn_ = new QPushButton(QStringLiteral("VST…"), this);
    vstBrowseBtn_->setToolTip(QStringLiteral("Load a .vst3 / .vst / .dll VST Instrument onto this Layer"));
    topBar->addWidget(vstBrowseBtn_);

    vstGuiBtn_ = new QPushButton(QStringLiteral("GUI"), this);
    vstGuiBtn_->setToolTip(QStringLiteral("Open native VST Instrument editor window"));
    vstGuiBtn_->setVisible(false);
    topBar->addWidget(vstGuiBtn_);

    createClipBtn_ = new QPushButton(QStringLiteral("+ MIDI Clip"), this);
    ui::applyStoredStyle(createClipBtn_, 
        QStringLiteral("background:#1D3831;color:#80FFD2;border:1px solid #3C7A6A;font-weight:600;"));
    createClipBtn_->setToolTip(QStringLiteral("Create a new DAW MIDI Clip in the selected slot"));
    topBar->addWidget(createClipBtn_);

    visualMenuBtn_ = new QPushButton(QStringLiteral("+ Visual ▾"), this);
    ui::applyStoredStyle(visualMenuBtn_, 
        QStringLiteral("background:#222834;color:#FFB454;border:1px solid #5E4B2E;font-weight:600;"));
    visualMenuBtn_->setToolTip(QStringLiteral(
        "Attach, change, or remove a MIDI-reactive Visual Generator or Video/Image on this MIDI Clip"));
    visualMenuBtn_->setVisible(false);
    topBar->addWidget(visualMenuBtn_);

    routeNodeBtn_ = new QPushButton(QStringLiteral("+ MIDI In"), this);
    ui::applyStoredStyle(routeNodeBtn_, 
        QStringLiteral("background:#2C2240;color:#D2B8FF;border:1px solid #6E54A3;font-weight:600;"));
    routeNodeBtn_->setToolTip(
        QStringLiteral("Insert and connect a MIDI In module inside this clip's Node Graph"));
    routeNodeBtn_->setVisible(false);
    topBar->addWidget(routeNodeBtn_);

    nodeEditorBtn_ = new QPushButton(QStringLiteral("Node Editor"), this);
    ui::applyStoredStyle(nodeEditorBtn_, 
        QStringLiteral("background:#24203A;color:#D2B8FF;border:1px solid #5A4A8A;font-weight:600;"));
    nodeEditorBtn_->setToolTip(QStringLiteral(
        "Open this clip's Node Graph instrument editor (Node Instrument)"));
    nodeEditorBtn_->setVisible(false);
    topBar->addWidget(nodeEditorBtn_);

    drawModeBtn_ = new QPushButton(QStringLiteral("Draw"), this);
    drawModeBtn_->setCheckable(true);
    drawModeBtn_->setChecked(true);
    drawModeBtn_->setToolTip(QStringLiteral(
        "Toggle Draw/Pencil (click places notes, drag on empty roll selects) vs Select/Pointer "
        "(click/drag selects, double-click places) [Shortcut: B]"));
    editBar->addWidget(drawModeBtn_);

    pianoModeBtn_ = new QPushButton(QStringLiteral("Piano"), this);
    pianoModeBtn_->setCheckable(true);
    pianoModeBtn_->setChecked(true);
    drumModeBtn_ = new QPushButton(QStringLiteral("Drum"), this);
    drumModeBtn_->setCheckable(true);
    editBar->addWidget(pianoModeBtn_);
    editBar->addWidget(drumModeBtn_);

    lengthCombo_ = new QComboBox(this);
    lengthCombo_->addItem(QStringLiteral("1/2 Bar"), 2.0);
    lengthCombo_->addItem(QStringLiteral("1 Bar"), 4.0);
    lengthCombo_->addItem(QStringLiteral("2 Bars"), 8.0);
    lengthCombo_->addItem(QStringLiteral("3 Bars"), 12.0);
    lengthCombo_->addItem(QStringLiteral("4 Bars"), 16.0);
    lengthCombo_->addItem(QStringLiteral("6 Bars"), 24.0);
    lengthCombo_->addItem(QStringLiteral("8 Bars"), 32.0);
    lengthCombo_->addItem(QStringLiteral("16 Bars"), 64.0);
    lengthCombo_->setCurrentIndex(1);
    lengthCombo_->setToolTip(QStringLiteral("MIDI Clip loop length"));
    editBar->addWidget(lengthCombo_);

    dupLoopBtn_ = new QPushButton(QStringLiteral("×2"), this);
    dupLoopBtn_->setFixedWidth(28);
    dupLoopBtn_->setToolTip(
        QStringLiteral("Duplicate Loop (×2): doubles clip length and copies all notes into the second half"));
    editBar->addWidget(dupLoopBtn_);

    gridCombo_ = new QComboBox(this);
    gridCombo_->addItem(QStringLiteral("1/4"), 1);
    gridCombo_->addItem(QStringLiteral("1/8"), 2);
    gridCombo_->addItem(QStringLiteral("1/8T"), 3);
    gridCombo_->addItem(QStringLiteral("1/16"), 4);
    gridCombo_->addItem(QStringLiteral("1/16T"), 6);
    gridCombo_->addItem(QStringLiteral("1/32"), 8);
    gridCombo_->setCurrentIndex(3);
    gridCombo_->setToolTip(QStringLiteral("Snap grid subdivision"));
    editBar->addWidget(gridCombo_);

    keyCombo_ = new QComboBox(this);
    for (int k = 0; k < 12; ++k)
        keyCombo_->addItem(QLatin1String(core::midiClipKeyName(k)), k);
    editBar->addWidget(keyCombo_);

    scaleCombo_ = new QComboBox(this);
    scaleCombo_->addItem(QStringLiteral("Chromatic"), -1);
    for (int s = 0; s < core::midiClipScaleCount(); ++s)
        scaleCombo_->addItem(QLatin1String(core::midiClipScaleName(s)), s);
    scaleCombo_->setCurrentIndex(2); // Natural Minor
    editBar->addWidget(scaleCombo_);

    foldCheck_ = new QCheckBox(QStringLiteral("Fold"), this);
    editBar->addWidget(foldCheck_);

    muteMediaCheck_ = new QCheckBox(QStringLiteral("Mute Media"), this);
    muteMediaCheck_->setToolTip(QStringLiteral(
        "Mute original video/audio track so only the Layer Instrument plays"));
    muteMediaCheck_->setVisible(false);
    editBar->addWidget(muteMediaCheck_);

    topBar->addStretch(1);

    editBar->addStretch(1);

    zoomOutBtn_ = new QPushButton(QStringLiteral("−"), this);
    zoomOutBtn_->setFixedWidth(22);
    zoomOutBtn_->setToolTip(QStringLiteral("Zoom Out Horizontally (Alt+Wheel)"));
    zoomFitBtn_ = new QPushButton(QStringLiteral("Fit"), this);
    zoomFitBtn_->setFixedWidth(30);
    zoomFitBtn_->setToolTip(QStringLiteral("Fit Full Clip Loop Horizontally"));
    zoomInBtn_ = new QPushButton(QStringLiteral("+"), this);
    zoomInBtn_->setFixedWidth(22);
    zoomInBtn_->setToolTip(QStringLiteral("Zoom In Horizontally (Alt+Wheel)"));
    editBar->addWidget(zoomOutBtn_);
    editBar->addWidget(zoomFitBtn_);
    editBar->addWidget(zoomInBtn_);

    clearBtn_ = new QPushButton(QStringLiteral("Clear"), this);
    topBar->addWidget(clearBtn_);

    toolsToggleBtn_ = new QPushButton(QStringLiteral("Tools ▾"), this);
    toolsToggleBtn_->setCheckable(true);
    toolsToggleBtn_->setChecked(false);
    topBar->addWidget(toolsToggleBtn_);

    root->addWidget(wrapHorizontalToolRow(this, topBar));
    root->addWidget(wrapHorizontalToolRow(this, editBar));

    // --- 1B. Built-in Synth / Drum Quick Macro Strip (DAW Track Sound Controls) ---
    macroBar_ = new QFrame(this);
    ui::applyStoredStyle(macroBar_, 
        QStringLiteral("QFrame{background:#14181E;border:1px solid #242A33;border-radius:3px;}"));
    auto* macroLay = new QHBoxLayout(macroBar_);
    macroLay->setContentsMargins(7, 2, 7, 2);
    macroLay->setSpacing(10);
    auto* macroTitle = new QLabel(QStringLiteral("SYNTH MACROS"), macroBar_);
    ui::applyStoredStyle(macroTitle, 
        QStringLiteral("color:#80FFD2;font-size:9px;font-weight:700;border:none;"));
    macroLay->addWidget(macroTitle);

    envMenuBtn_ = new QPushButton(QStringLiteral("Envelope Synth Macros \u25be"), macroBar_);
    envMenuBtn_->setCheckable(true);
    envMenuBtn_->setToolTip(QStringLiteral(
        "Envelope Synth Macros: automate the Synth Macro sliders with timeline keyframes "
        "drawn in the piano roll area. Each clip stores its own envelope so clips on the same "
        "instrument can sound different."));
    ui::applyStoredStyle(envMenuBtn_, QStringLiteral(
        "QPushButton{background:#1A2028;border:1px solid #4A5260;border-radius:3px;"
        "padding:2px 6px;color:#FFCE6B;font-size:9px;font-weight:700;}"
        "QPushButton:hover{background:#242C36;}"
        "QPushButton:checked{background:#3A2E16;border:1px solid #FFCE6B;color:#FFE0A3;}"));
    macroLay->addWidget(envMenuBtn_);
    envStatusLbl_ = new QLabel(macroBar_);
    ui::applyStoredStyle(envStatusLbl_,
        QStringLiteral("color:#FFCE6B;font-size:9px;font-weight:700;border:none;"));
    envStatusLbl_->setVisible(false);
    macroLay->addWidget(envStatusLbl_);
    connect(envMenuBtn_, &QPushButton::clicked, this, [this] {
        showMacroEnvelopeMenu();
        envMenuBtn_->setChecked(!activeEnvelopeKey_.empty());
    });

    for (size_t m = 0; m < macroSlots_.size(); ++m) {
        auto& slot = macroSlots_[m];
        slot.wrap = new QWidget(macroBar_);
        ui::applyStoredStyle(slot.wrap, QStringLiteral("border:none;"));
        auto* sl = new QHBoxLayout(slot.wrap);
        sl->setContentsMargins(0, 0, 0, 0);
        sl->setSpacing(4);
        slot.nameLbl = new QLabel(QStringLiteral("Param"), slot.wrap);
        ui::applyStoredStyle(slot.nameLbl, QStringLiteral("color:#9AA3B0;font-size:10px;border:none;"));
        slot.slider = new QSlider(Qt::Horizontal, slot.wrap);
        slot.slider->setRange(0, 1000);
        slot.slider->setMinimumWidth(68);
        slot.valLbl = new QLabel(QStringLiteral("0"), slot.wrap);
        slot.valLbl->setFixedWidth(40);
        ui::applyStoredStyle(slot.valLbl, QStringLiteral("color:#D4DCE8;font-size:10px;border:none;"));
        sl->addWidget(slot.nameLbl);
        sl->addWidget(slot.slider, 1);
        sl->addWidget(slot.valLbl);
        macroLay->addWidget(slot.wrap, 1);

        connect(slot.slider, &QSlider::valueChanged, this, [this, m](int v) {
            if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
            if (macroSlots_[m].automated) return;
            const auto& b = macroSlots_[m].binding;
            if (!b.key || !*b.key) return;
            const float norm = std::clamp(v / 1000.0f, 0.0f, 1.0f);
            float realVal = 0.0f;
            if (b.logarithmic && b.minVal > 0.0f) {
                realVal = b.minVal * std::pow(b.maxVal / b.minVal, norm);
            } else {
                realVal = b.minVal + (b.maxVal - b.minVal) * norm;
            }
            if (b.integer) realVal = std::round(realVal);
            macroSlots_[m].valLbl->setText(
                b.integer ? QString::number(static_cast<int>(realVal))
                          : (realVal >= 100.0f ? QString::number(static_cast<int>(std::lround(realVal)))
                                               : QString::number(realVal, 'f', 2)));

            if (!ctx_.layerInstrument.params.is_object())
                ctx_.layerInstrument.params = core::json::object();
            ctx_.layerInstrument.params[b.key] = realVal;
            onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, ctx_.layerInstrument);
        });
    }
    macroBar_->setVisible(true);
    macroScroll_ = new QScrollArea(this);
    macroScroll_->setFrameShape(QFrame::NoFrame);
    macroScroll_->setWidgetResizable(true);
    macroScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    macroScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    macroScroll_->setWidget(macroBar_);
    macroScroll_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    macroScroll_->setFixedHeight(macroBar_->sizeHint().height() +
                                 macroScroll_->horizontalScrollBar()->sizeHint().height() + 2);
    macroScroll_->setVisible(false);
    root->addWidget(macroScroll_);

    // --- 2. Split Body: Piano/Drum Roll Canvas (Left) + Nota Tools Rail (Right) ---
    auto* bodySplitter = new QSplitter(Qt::Horizontal, this);
    bodySplitter->setChildrenCollapsible(false);
    bodySplitter->setHandleWidth(4);

    canvas_ = new MidiRollCanvas(bodySplitter);

    toolsRail_ = new QFrame(bodySplitter);
    toolsRail_->setMinimumWidth(160);
    ui::applyStoredStyle(toolsRail_, 
        QStringLiteral("QFrame{background:#14171C;border:1px solid #262B33;border-radius:4px;}"));
    auto* railLay = new QVBoxLayout(toolsRail_);
    railLay->setContentsMargins(8, 7, 8, 7);
    railLay->setSpacing(5);

    auto* tabRow = new QHBoxLayout();
    tabRow->setSpacing(4);
    genTabBtn_ = new QPushButton(QStringLiteral("Generate"), toolsRail_);
    genTabBtn_->setCheckable(true);
    genTabBtn_->setChecked(true);
    txTabBtn_ = new QPushButton(QStringLiteral("Transform"), toolsRail_);
    txTabBtn_->setCheckable(true);
    tabRow->addWidget(genTabBtn_, 1);
    tabRow->addWidget(txTabBtn_, 1);
    railLay->addLayout(tabRow);

    toolPickerCombo_ = new QComboBox(toolsRail_);
    railLay->addWidget(toolPickerCombo_);

    auto makeLabeledCombo = [&](const QString& title, QLabel*& outLbl, QComboBox*& outBox,
                                QWidget*& outRow) {
        outRow = new QWidget(toolsRail_);
        ui::applyStoredStyle(outRow, QStringLiteral("border:none;"));
        auto* h = new QHBoxLayout(outRow);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(6);
        outLbl = new QLabel(title, outRow);
        outLbl->setFixedWidth(62);
        ui::applyStoredStyle(outLbl, QStringLiteral("color:#8E97A4;font-size:10px;border:none;"));
        outBox = new QComboBox(outRow);
        h->addWidget(outLbl);
        h->addWidget(outBox, 1);
        railLay->addWidget(outRow);
    };

    QWidget* partRowDummy = nullptr;
    makeLabeledCombo(QStringLiteral("Part"), partOrModeLabel_, partOrModeCombo_, partRowDummy);
    makeLabeledCombo(QStringLiteral("Genre A"), partOrModeLabel_, genreACombo_, genreARow_);
    partOrModeLabel_ = partRowDummy->findChild<QLabel*>();

    QLabel* genreBLbl = nullptr;
    makeLabeledCombo(QStringLiteral("Mix With"), genreBLbl, genreBCombo_, genreBRow_);

    QLabel* bassStyleLbl = nullptr;
    makeLabeledCombo(QStringLiteral("Bass Style"), bassStyleLbl, bassStyleCombo_, bassStyleRow_);
    bassStyleCombo_->setToolTip(QStringLiteral(
        "Kick/bass genre library for Bassline: bass register, rhythm, sub balance and groove"));
    bassStyleCombo_->addItem(QStringLiteral("Auto (Genre A/B)"), QString());
    for (const auto& style : core::midiBassStyles()) {
        bassStyleCombo_->addItem(QString::fromLatin1(style.name), QString::fromLatin1(style.id));
    }

    const auto& genres = core::midiPartGenres();
    genreBCombo_->addItem(QStringLiteral("None"), QString());
    for (const auto& g : genres) {
        const QString gid = QString::fromLatin1(g.id);
        const QString gname = QString::fromLatin1(g.name);
        genreACombo_->addItem(gname, gid);
        genreBCombo_->addItem(gname, gid);
    }

    auto makeSliderRow = [&](const QString& title, int minV, int maxV, int initV,
                             QLabel*& outTitle, QSlider*& outSlider, QLabel*& outVal,
                             QWidget*& outRow) {
        outRow = new QWidget(toolsRail_);
        ui::applyStoredStyle(outRow, QStringLiteral("border:none;"));
        auto* h = new QHBoxLayout(outRow);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(5);
        outTitle = new QLabel(title, outRow);
        outTitle->setFixedWidth(62);
        ui::applyStoredStyle(outTitle, QStringLiteral("color:#8E97A4;font-size:10px;border:none;"));
        outSlider = new QSlider(Qt::Horizontal, outRow);
        outSlider->setRange(minV, maxV);
        outSlider->setValue(initV);
        outVal = new QLabel(QString::number(initV), outRow);
        outVal->setFixedWidth(34);
        outVal->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui::applyStoredStyle(outVal, QStringLiteral("color:#B8C1CE;font-size:10px;border:none;"));
        h->addWidget(outTitle);
        h->addWidget(outSlider, 1);
        h->addWidget(outVal);
        railLay->addWidget(outRow);
    };

    QLabel* mixTitle = nullptr;
    makeSliderRow(QStringLiteral("Mix A/B"), 0, 100, 50, mixTitle, mixSlider_, mixValLabel_, mixRow_);

    altBarsCheck_ = new QCheckBox(QStringLiteral("Alternate Bars (A / B)"), toolsRail_);
    ui::applyStoredStyle(altBarsCheck_, QStringLiteral("border:none;font-size:10px;color:#9BA4B2;"));
    railLay->addWidget(altBarsCheck_);

    QWidget* denRow = nullptr;
    makeSliderRow(QStringLiteral("Density"), 0, 100, 55, densityTitleLabel_, densitySlider_,
                  densityValLabel_, denRow);
    QWidget* varRow = nullptr;
    makeSliderRow(QStringLiteral("Variation"), 0, 100, 25, variationTitleLabel_, variationSlider_,
                  variationValLabel_, varRow);

    QWidget* rateRow = nullptr;
    makeLabeledCombo(QStringLiteral("Octave"), rateOrOctLabel_, rateOrOctCombo_, rateRow);

    makeSliderRow(QStringLiteral("Steps"), 1, 32, 16, stepsTitleLabel_, stepsSlider_,
                  stepsValLabel_, stepsRow_);

    railLay->addStretch(1);

    auto* seedRow = new QHBoxLayout();
    seedRow->setSpacing(4);
    seedLabel_ = new QLabel(QStringLiteral("SEED #1"), toolsRail_);
    ui::applyStoredStyle(seedLabel_, QStringLiteral("color:#8E97A4;font-size:10px;font-weight:700;border:none;"));
    rerollBtn_ = new QPushButton(QStringLiteral("Reroll"), toolsRail_);
    surpriseBtn_ = new QPushButton(QStringLiteral("Surprise"), toolsRail_);
    seedRow->addWidget(seedLabel_, 1);
    seedRow->addWidget(rerollBtn_);
    seedRow->addWidget(surpriseBtn_);
    railLay->addLayout(seedRow);

    auto* blendRow = new QHBoxLayout();
    blendRow->setSpacing(4);
    replaceBtn_ = new QPushButton(QStringLiteral("Replace"), toolsRail_);
    replaceBtn_->setCheckable(true);
    replaceBtn_->setChecked(true);
    addBtn_ = new QPushButton(QStringLiteral("Add / Layer"), toolsRail_);
    addBtn_->setCheckable(true);
    blendRow->addWidget(replaceBtn_, 1);
    blendRow->addWidget(addBtn_, 1);
    railLay->addLayout(blendRow);

    statusLabel_ = new QLabel(QStringLiteral("Ready — adjust or press Reroll to preview"), toolsRail_);
    ui::applyStoredStyle(statusLabel_, QStringLiteral("color:#80FFD2;font-size:10px;border:none;"));
    railLay->addWidget(statusLabel_);
    instrumentRouteLabel_ = new QLabel(toolsRail_);
    ui::applyStoredStyle(instrumentRouteLabel_,
                         QStringLiteral("color:#9A9FA6;font-size:10px;border:none;"));
    instrumentRouteLabel_->setWordWrap(true);
    railLay->addWidget(instrumentRouteLabel_);

    auto* commitRow = new QHBoxLayout();
    commitRow->setSpacing(5);
    revertBtn_ = new QPushButton(QStringLiteral("Revert"), toolsRail_);
    applyBtn_ = new QPushButton(QStringLiteral("Apply"), toolsRail_);
    applyBtn_->setObjectName(QStringLiteral("primaryApply"));
    applyBtn_->setEnabled(false);
    commitRow->addWidget(revertBtn_, 1);
    commitRow->addWidget(applyBtn_, 2);
    railLay->addLayout(commitRow);

    toolsScroll_ = new QScrollArea(this);
    toolsScroll_->setFrameShape(QFrame::NoFrame);
    toolsScroll_->setWidgetResizable(true);
    toolsScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    toolsScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    toolsScroll_->setWidget(toolsRail_);
    toolsScroll_->setMinimumWidth(140);
    toolsScroll_->setVisible(false);
    bodySplitter->addWidget(canvas_);
    bodySplitter->addWidget(toolsScroll_);
    bodySplitter->setStretchFactor(0, 1);
    bodySplitter->setStretchFactor(1, 0);
    bodySplitter->setSizes({800, 266});
    root->addWidget(bodySplitter, 1);

    if (qApp) qApp->installEventFilter(this);

    // Test hook: open the Generate tools rail and select the first styled bassline so the
    // MIDI Clip bass-style library can be verified visually without synthetic mouse input.
    // RONA_MIDI_TOOLS=1
    if (qEnvironmentVariableIsSet("RONA_MIDI_TOOLS")) {
        QTimer::singleShot(900, this, [this] {
            toolsToggleBtn_->setChecked(true);
            if (bassStyleCombo_ && bassStyleCombo_->count() > 1)
                bassStyleCombo_->setCurrentIndex(1);
        });
    }

    // --- Signal Connections ---
    connect(toolsToggleBtn_, &QPushButton::toggled, toolsScroll_, &QWidget::setVisible);

    connect(playStopBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.layerIndex < 0 || ctx_.columnIndex < 0) return;
        if (!ctx_.hasClip && onCreateMidiClip) {
            createClipBtn_->click();
        }
        if (onToggleClipPlay) onToggleClipPlay(ctx_.layerIndex, ctx_.columnIndex);
    });

    connect(recordBtn_, &QPushButton::toggled, this, [this](bool armed) {
        recordArmed_ = armed;
        for (auto& rn : recHeldNotes_) rn.active = false;
        statusLabel_->setText(armed
                                  ? QStringLiteral("● OVERDUB ARMED — play MIDI controller or ⌨ Keys!")
                                  : QStringLiteral("Overdub stopped (%1 notes)").arg(ctx_.midi.notes.size()));
    });

    connect(compKeysBtn_, &QPushButton::toggled, this, [this](bool on) {
        computerKeysEnabled_ = on;
        if (!on) releaseAllComputerKeys();
        statusLabel_->setText(
            on ? QStringLiteral("⌨ Computer MIDI Keys ON (Oct C%1 · Z/X Oct · C/V Vel)").arg(computerOctave_)
               : QStringLiteral("⌨ Computer MIDI Keys OFF"));
    });

    connect(drawModeBtn_, &QPushButton::toggled, this, [this](bool draw) {
        drawModeBtn_->setText(draw ? QStringLiteral("Draw") : QStringLiteral("Select"));
        canvas_->setDrawMode(draw);
    });
    canvas_->onDrawModeChanged = [this](bool draw) {
        const QSignalBlocker b(drawModeBtn_);
        drawModeBtn_->setChecked(draw);
        drawModeBtn_->setText(draw ? QStringLiteral("Draw") : QStringLiteral("Select"));
    };
    canvas_->onTogglePlayRequested = [this] { playStopBtn_->click(); };
    canvas_->onSeekBeatRequested = [this](double beat) {
        if (ctx_.layerIndex >= 0 && ctx_.columnIndex >= 0 && onSeekClipBeat) {
            onSeekClipBeat(ctx_.layerIndex, ctx_.columnIndex, beat);
        }
    };

    connect(zoomInBtn_, &QPushButton::clicked, this, [this] { canvas_->zoomHorizontalBy(1.4); });
    connect(zoomOutBtn_, &QPushButton::clicked, this, [this] { canvas_->zoomHorizontalBy(1.0 / 1.4); });
    connect(zoomFitBtn_, &QPushButton::clicked, this, [this] { canvas_->resetZoomFit(); });

    connect(createClipBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.layerIndex < 0 || ctx_.columnIndex < 0 || !onCreateMidiClip) return;
        core::MidiClipData init;
        init.view_mode = drumModeBtn_->isChecked() ? 1 : 0;
        const std::string suggested =
            (init.view_mode == 1) ? std::string("drum_player") : std::string("poly_synth");
        onCreateMidiClip(ctx_.layerIndex, ctx_.columnIndex, init, suggested);
    });
    canvas_->onCreateRequested = [this] { createClipBtn_->click(); };

    connect(routeNodeBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.hasClip && ctx_.clipId != 0 && onConnectNodeMidiIn)
            onConnectNodeMidiIn(ctx_.clipId);
    });
    connect(nodeEditorBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.hasClip && ctx_.layerIndex >= 0 && ctx_.columnIndex >= 0 &&
            onOpenNodeEditor)
            onOpenNodeEditor(ctx_.layerIndex, ctx_.columnIndex);
    });
    connect(visualMenuBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.hasClip && ctx_.layerIndex >= 0 && ctx_.columnIndex >= 0 && onOpenVisualMenu) {
            onOpenVisualMenu(ctx_.layerIndex, ctx_.columnIndex,
                             visualMenuBtn_->mapToGlobal(QPoint(0, visualMenuBtn_->height())));
        }
    });

    connect(instCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
        const QString token = instCombo_->itemData(index).toString();
        if (token == QStringLiteral("browse_vst")) {
            if (onBrowseLayerVst) onBrowseLayerVst(ctx_.layerIndex);
            return;
        }
        core::LayerInstrumentSpec spec = ctx_.layerInstrument;
        if (token.startsWith(QStringLiteral("vst:"))) {
            spec.kind = "vst";
            spec.plugin_path = token.mid(4).toStdString();
            spec.plugin_name = instCombo_->itemText(index).toStdString();
            spec.state_b64.clear();
        } else {
            spec.kind = token.toStdString();
            spec.plugin_path.clear();
            spec.plugin_name.clear();
            spec.state_b64.clear();
        }
        spec.bypass = false;
        onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, spec);
    });
    connect(midiChanCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
        core::LayerInstrumentSpec spec = ctx_.layerInstrument;
        spec.midi_channel = midiChanCombo_->itemData(index).toInt();
        onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, spec);
    });
    connect(midiOutCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
        const QString token = midiOutCombo_->itemData(index).toString();
        core::LayerInstrumentSpec spec = ctx_.layerInstrument;
        if (token == QStringLiteral("off")) {
            spec.midi_out_enabled = false;
        } else {
            spec.midi_out_enabled = true;
            spec.midi_out_device =
                token == QStringLiteral("__default__") ? std::string("default")
                                                       : token.toStdString();
        }
        onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, spec);
    });
    connect(midiOutChanCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
        core::LayerInstrumentSpec spec = ctx_.layerInstrument;
        spec.midi_out_channel = std::clamp(midiOutChanCombo_->itemData(index).toInt(), 0, 16);
        onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, spec);
    });
    connect(midiOutOffsetSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (syncingUi_ || ctx_.layerIndex < 0 || !onLayerInstrumentChanged) return;
        const float offset = static_cast<float>(std::clamp(value, -200, 200));
        if (std::fabs(ctx_.layerInstrument.midi_out_offset_ms - offset) < 0.001f) return;
        core::LayerInstrumentSpec spec = ctx_.layerInstrument;
        spec.midi_out_offset_ms = offset;
        onLayerInstrumentChanged(ctx_.layerIndex, ctx_.columnIndex, spec);
    });

    connect(vstBrowseBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.layerIndex >= 0 && onBrowseLayerVst) onBrowseLayerVst(ctx_.layerIndex);
    });
    connect(vstGuiBtn_, &QPushButton::clicked, this, [this] {
        if (ctx_.layerIndex >= 0 && onOpenLayerVstGui) onOpenLayerVstGui(ctx_.layerIndex);
    });

    connect(pianoModeBtn_, &QPushButton::clicked, this, [this] {
        pianoModeBtn_->setChecked(true);
        drumModeBtn_->setChecked(false);
        if (!ctx_.hasClip) return;
        cancelPreview();
        core::MidiClipData next = ctx_.midi;
        next.view_mode = 0;
        commitDirectEdit(next, true);
        canvas_->centerOnNotes();
    });
    connect(drumModeBtn_, &QPushButton::clicked, this, [this] {
        drumModeBtn_->setChecked(true);
        pianoModeBtn_->setChecked(false);
        if (!ctx_.hasClip) return;
        cancelPreview();
        core::MidiClipData next = ctx_.midi;
        next.view_mode = 1;
        commitDirectEdit(next, true);
    });

    connect(lengthCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        cancelPreview();
        core::MidiClipData next = ctx_.midi;
        next.length_beats = static_cast<float>(lengthCombo_->itemData(idx).toDouble());
        next.notes = core::tidyMidiClipNotes(next.notes, next.length_beats);
        commitDirectEdit(next, true);
    });

    connect(dupLoopBtn_, &QPushButton::clicked, this, [this] {
        if (!ctx_.hasClip) return;
        cancelPreview();
        core::MidiClipData doubled = core::duplicateMidiClipLoop(ctx_.midi, 64.0f);
        if (std::fabs(doubled.length_beats - ctx_.midi.length_beats) < 0.01f) {
            statusLabel_->setText(QStringLiteral("Maximum 16-bar (64 beat) clip length reached"));
            return;
        }
        commitDirectEdit(doubled, true);
        statusLabel_->setText(
            QStringLiteral("Duplicated loop → %1 Bars (%2 notes)")
                .arg(doubled.length_beats / 4.0f, 0, 'g', 3)
                .arg(doubled.notes.size()));
    });

    connect(gridCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.grid_division = gridCombo_->itemData(idx).toInt();
        commitDirectEdit(next, true);
    });
    connect(keyCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.scale_root = keyCombo_->itemData(idx).toInt();
        commitDirectEdit(next, true);
        if (previewActive_) runToolPreview();
    });
    connect(scaleCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        const int sc = scaleCombo_->itemData(idx).toInt();
        next.scale_enabled = (sc >= 0);
        if (sc >= 0) next.scale_mode = sc;
        commitDirectEdit(next, true);
        if (previewActive_) runToolPreview();
    });
    connect(foldCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.fold_scale = on;
        commitDirectEdit(next, true);
    });
    connect(muteMediaCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.mute_media_audio = on;
        commitDirectEdit(next, true);
    });
    connect(clearBtn_, &QPushButton::clicked, this, [this] {
        if (!ctx_.hasClip) return;
        cancelPreview();
        core::MidiClipData next = ctx_.midi;
        next.notes.clear();
        commitDirectEdit(next, true);
    });

    canvas_->onNotesEdited = [this](const core::MidiClipData& next, bool pushUndo) {
        if (!ctx_.hasClip) return;
        if (previewActive_) {
            previewActive_ = false;
            applyBtn_->setEnabled(false);
        }
        commitDirectEdit(next, pushUndo);
    };
    canvas_->onAudition = [this](int pitch, float vel, bool on) {
        if (ctx_.layerIndex >= 0 && onAuditionNote)
            onAuditionNote(ctx_.layerIndex, pitch, vel, on);
    };
    canvas_->onSelectionChanged = [this] {
        const auto sel = canvas_->selectedIndices();
        if (!previewActive_) {
            statusLabel_->setText(sel.empty()
                                      ? QStringLiteral("Clip: %1 notes").arg(ctx_.midi.notes.size())
                                      : QStringLiteral("Scope: %1 selected notes").arg(sel.size()));
        }
    };
    canvas_->onExitEnvelopeRequested = [this] { setEnvelopeTarget(std::string()); };

    // Tools Rail connections
    connect(genTabBtn_, &QPushButton::clicked, this, [this] {
        toolKindTransform_ = false;
        genTabBtn_->setChecked(true);
        txTabBtn_->setChecked(false);
        cancelPreview();
        rebuildToolParamsUi();
    });
    connect(txTabBtn_, &QPushButton::clicked, this, [this] {
        toolKindTransform_ = true;
        txTabBtn_->setChecked(true);
        genTabBtn_->setChecked(false);
        cancelPreview();
        rebuildToolParamsUi();
    });
    connect(toolPickerCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (toolKindTransform_) selectedTxTool_ = idx;
        else selectedGenTool_ = idx;
        cancelPreview();
        rebuildToolParamsUi();
        runToolPreview();
    });

    auto triggerPreviewOnChange = [this] {
        if (syncingUi_) return;
        mixValLabel_->setText(QStringLiteral("%1%").arg(mixSlider_->value()));
        densityValLabel_->setText(QStringLiteral("%1%").arg(densitySlider_->value()));
        variationValLabel_->setText(QStringLiteral("%1%").arg(variationSlider_->value()));
        stepsValLabel_->setText(QString::number(stepsSlider_->value()));
        const bool isPart = !toolKindTransform_ && selectedGenTool_ == 0;
        const bool isBass = isPart && partOrModeCombo_->currentIndex() == 0;
        const bool customBass = isBass && bassStyleCombo_->currentIndex() > 0;
        if (bassStyleRow_) bassStyleRow_->setVisible(isBass);
        genreARow_->setEnabled(!customBass);
        genreBRow_->setEnabled(!customBass);
        mixRow_->setEnabled(!customBass && genreBCombo_->currentIndex() > 0);
        altBarsCheck_->setEnabled(genreBCombo_->currentIndex() > 0);
        runToolPreview();
    };
    connect(partOrModeCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(genreACombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(genreBCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(bassStyleCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(rateOrOctCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(mixSlider_, &QSlider::valueChanged, this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(altBarsCheck_, &QCheckBox::toggled, this,
            [triggerPreviewOnChange](bool) { triggerPreviewOnChange(); });
    connect(densitySlider_, &QSlider::valueChanged, this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(variationSlider_, &QSlider::valueChanged, this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(stepsSlider_, &QSlider::valueChanged, this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });

    connect(rerollBtn_, &QPushButton::clicked, this, [this] {
        static std::mt19937 sRng{std::random_device{}()};
        toolSeed_ = (sRng() % 9998u) + 1u;
        seedLabel_->setText(QStringLiteral("SEED #%1").arg(toolSeed_));
        runToolPreview();
    });
    connect(surpriseBtn_, &QPushButton::clicked, this, [this] { surpriseTool(); });
    connect(replaceBtn_, &QPushButton::clicked, this, [this] {
        toolBlend_ = core::MidiClipBlend::Replace;
        replaceBtn_->setChecked(true);
        addBtn_->setChecked(false);
        if (previewActive_) runToolPreview();
    });
    connect(addBtn_, &QPushButton::clicked, this, [this] {
        toolBlend_ = core::MidiClipBlend::Add;
        addBtn_->setChecked(true);
        replaceBtn_->setChecked(false);
        if (previewActive_) runToolPreview();
    });
    connect(applyBtn_, &QPushButton::clicked, this, [this] { applyToolPreview(); });
    connect(revertBtn_, &QPushButton::clicked, this, [this] { cancelPreview(true); });

    rebuildToolParamsUi();
}

bool MidiClipPanel::eventFilter(QObject* watched, QEvent* event) {
    if (!computerKeysEnabled_ || !isVisible()) {
        return QWidget::eventFilter(watched, event);
    }
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) {
        return QWidget::eventFilter(watched, event);
    }

    // Never hijack typing inside text edits or spin boxes!
    QWidget* fw = QApplication::focusWidget();
    if (fw && (qobject_cast<QLineEdit*>(fw) || qobject_cast<QAbstractSpinBox*>(fw) ||
               qobject_cast<QPlainTextEdit*>(fw) || qobject_cast<QTextEdit*>(fw))) {
        return QWidget::eventFilter(watched, event);
    }

    auto* ke = static_cast<QKeyEvent*>(event);
    if (ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
        return QWidget::eventFilter(watched, event);
    }
    if (ke->isAutoRepeat()) return true;

    const int key = ke->key();
    if (event->type() == QEvent::KeyPress) {
        if (key == Qt::Key_Z) {
            computerOctave_ = std::max(0, computerOctave_ - 1);
            statusLabel_->setText(
                QStringLiteral("⌨ Computer MIDI Keys: Octave C%1").arg(computerOctave_));
            return true;
        }
        if (key == Qt::Key_X) {
            computerOctave_ = std::min(7, computerOctave_ + 1);
            statusLabel_->setText(
                QStringLiteral("⌨ Computer MIDI Keys: Octave C%1").arg(computerOctave_));
            return true;
        }
        if (key == Qt::Key_C) {
            computerVelocity_ = std::max(0.15f, computerVelocity_ - 0.15f);
            statusLabel_->setText(QStringLiteral("⌨ Computer MIDI Keys: Velocity %1%")
                                      .arg(static_cast<int>(std::lround(computerVelocity_ * 100.0f))));
            return true;
        }
        if (key == Qt::Key_V) {
            computerVelocity_ = std::min(1.0f, computerVelocity_ + 0.15f);
            statusLabel_->setText(QStringLiteral("⌨ Computer MIDI Keys: Velocity %1%")
                                      .arg(static_cast<int>(std::lround(computerVelocity_ * 100.0f))));
            return true;
        }
    }

    auto semitoneForKey = [](int k) -> int {
        switch (k) {
        case Qt::Key_A: return 0;  // C
        case Qt::Key_W: return 1;  // C#
        case Qt::Key_S: return 2;  // D
        case Qt::Key_E: return 3;  // D#
        case Qt::Key_D: return 4;  // E
        case Qt::Key_F: return 5;  // F
        case Qt::Key_T: return 6;  // F#
        case Qt::Key_G: return 7;  // G
        case Qt::Key_Y: return 8;  // G#
        case Qt::Key_H: return 9;  // A
        case Qt::Key_U: return 10; // A#
        case Qt::Key_J: return 11; // B
        case Qt::Key_K: return 12; // C+1
        case Qt::Key_O: return 13; // C#+1
        case Qt::Key_L: return 14; // D+1
        case Qt::Key_P: return 15; // D#+1
        case Qt::Key_Semicolon: return 16; // E+1
        default: return -1;
        }
    };

    const int semi = semitoneForKey(key);
    if (semi < 0) return QWidget::eventFilter(watched, event);

    if (event->type() == QEvent::KeyPress) {
        if (heldComputerKeyPitch_.count(key)) return true;
        const int pitch = (ctx_.midi.view_mode == 1)
                              ? std::clamp(semi, 0, 15)
                              : std::clamp((computerOctave_ + 1) * 12 + semi, 0, 127);
        heldComputerKeyPitch_[key] = pitch;
        if (ctx_.layerIndex >= 0) {
            if (onComputerMidiNote) onComputerMidiNote(ctx_.layerIndex, pitch, computerVelocity_, true);
            else if (onAuditionNote) onAuditionNote(ctx_.layerIndex, pitch, computerVelocity_, true);
        }
        return true;
    } else {
        const auto it = heldComputerKeyPitch_.find(key);
        if (it != heldComputerKeyPitch_.end()) {
            const int pitch = it->second;
            heldComputerKeyPitch_.erase(it);
            if (ctx_.layerIndex >= 0) {
                if (onComputerMidiNote) onComputerMidiNote(ctx_.layerIndex, pitch, 0.0f, false);
                else if (onAuditionNote) onAuditionNote(ctx_.layerIndex, pitch, 0.0f, false);
            }
        }
        return true;
    }
}

void MidiClipPanel::releaseAllComputerKeys() {
    for (const auto& [k, pitch] : heldComputerKeyPitch_) {
        (void)k;
        if (ctx_.layerIndex >= 0) {
            if (onComputerMidiNote) onComputerMidiNote(ctx_.layerIndex, pitch, 0.0f, false);
            else if (onAuditionNote) onAuditionNote(ctx_.layerIndex, pitch, 0.0f, false);
        }
    }
    heldComputerKeyPitch_.clear();
}

void MidiClipPanel::ingestRecordedMidi(int layerIndex, int pitch, float velocity, bool noteOn,
                                       double continuousBeatPos) {
    if (!recordArmed_ || layerIndex != ctx_.layerIndex || layerIndex < 0) return;
    pitch = std::clamp(pitch, 0, 127);

    // Auto-create and auto-start the clip on first recorded NoteOn if the slot is empty or stopped!
    if (noteOn && !ctx_.hasClip && ctx_.columnIndex >= 0 && onCreateMidiClip) {
        core::MidiClipData init;
        init.view_mode = (ctx_.layerInstrument.kind == "drum_player" ||
                          ctx_.layerInstrument.kind == "drum_synth")
                             ? 1
                             : 0;
        const std::string suggested =
            (init.view_mode == 1) ? std::string("drum_player") : std::string("poly_synth");
        onCreateMidiClip(ctx_.layerIndex, ctx_.columnIndex, init, suggested);
    }
    if (!ctx_.hasClip) return;

    if (noteOn && !ctx_.isPlaying && ctx_.columnIndex >= 0 && onToggleClipPlay) {
        onToggleClipPlay(ctx_.layerIndex, ctx_.columnIndex);
        continuousBeatPos = 0.0;
    }

    if (ctx_.midi.view_mode == 1 && pitch >= 35) {
        pitch = core::gmDrumToPad16(pitch);
    }

    const double loopLen = std::max(1.0, static_cast<double>(ctx_.midi.length_beats));
    ActiveRecNote& slot = recHeldNotes_[static_cast<size_t>(pitch)];

    if (noteOn) {
        slot.startContinuousBeat = std::max(0.0, continuousBeatPos);
        slot.velocity = std::clamp(velocity, 0.05f, 1.0f);
        slot.active = true;
    } else if (slot.active) {
        slot.active = false;
        const double step = 1.0 / std::max(1, ctx_.midi.grid_division);
        double dur = std::max(0.0625, continuousBeatPos - slot.startContinuousBeat);
        dur = std::min(dur, loopLen);
        double wrappedStart = std::fmod(slot.startContinuousBeat, loopLen);
        if (wrappedStart < 0.0) wrappedStart += loopLen;
        // Light input grid quantization (50% magnetic snap if within 35% of grid line)
        const double nearestGrid = std::round(wrappedStart / step) * step;
        if (std::fabs(nearestGrid - wrappedStart) < step * 0.35) {
            wrappedStart = std::fmod(nearestGrid, loopLen);
        }
        core::MidiClipNote recorded;
        recorded.pitch = pitch;
        recorded.start = std::clamp(wrappedStart, 0.0, std::max(0.0, loopLen - 0.03125));
        recorded.length = std::clamp(dur, 0.0625, loopLen - recorded.start);
        recorded.velocity = slot.velocity;
        recorded.chance = 1.0f;

        core::MidiClipData next = ctx_.midi;
        next.notes.push_back(recorded);
        next.notes = core::deoverlapMidiClipNotes(next.notes, next.length_beats);
        commitDirectEdit(next, true);
        statusLabel_->setText(
            QStringLiteral("● Recorded note %1 (%2 notes total)").arg(pitch).arg(next.notes.size()));
    }
}

void MidiClipPanel::rebuildInstrumentCombo() {
    const QSignalBlocker block(instCombo_);
    instCombo_->clear();
    instCombo_->addItem(QStringLiteral("Instrument: None"), QStringLiteral("none"));
    instCombo_->addItem(QStringLiteral("808 Drum Player (WAV)"), QStringLiteral("drum_player"));
    instCombo_->addItem(QStringLiteral("Analog Drum Machine"), QStringLiteral("drum_synth"));
    instCombo_->addItem(QStringLiteral("Model D Moog Synth"), QStringLiteral("model_d"));
    instCombo_->addItem(QStringLiteral("Wavetable Synth"), QStringLiteral("wavetable"));
    instCombo_->addItem(QStringLiteral("Poly / Acid Synth"), QStringLiteral("poly_synth"));
    instCombo_->addItem(QStringLiteral("Karplus-Strong Pluck"), QStringLiteral("karplus_strong"));
    instCombo_->addItem(QStringLiteral("Metallic Gamelan"), QStringLiteral("metallic"));
    instCombo_->addItem(QStringLiteral("Node Instrument (MIDI Layer -> Node Graph)"),
                        QStringLiteral("node"));

    const auto vstList = VstHostManager::instance().availablePlugins(false);
    for (const auto& vp : vstList) {
        instCombo_->addItem(
            QStringLiteral("VST: %1").arg(QString::fromStdString(vp.name)),
            QStringLiteral("vst:") + QString::fromStdString(vp.path));
    }
    instCombo_->addItem(QStringLiteral("Browse VST3 / VST2 (.vst3 / .vst / .dll)…"),
                        QStringLiteral("browse_vst"));
}

void MidiClipPanel::rebuildMidiOutCombo() {
    const QSignalBlocker block(midiOutCombo_);
    midiOutCombo_->clear();
    midiOutCombo_->addItem(QStringLiteral("MIDI Out: Off"), QStringLiteral("off"));
    midiOutCombo_->addItem(QStringLiteral("MIDI Out: Default"), QStringLiteral("__default__"));
    for (const std::string& md : MidiOutput::instance().devices()) {
        midiOutCombo_->addItem(QStringLiteral("MIDI Out: %1").arg(QString::fromStdString(md)),
                               QString::fromStdString(md));
    }
}

void MidiClipPanel::setNodeEditorEnabled(bool enabled) {
    nodeEditorEnabled_ = enabled;
    if (!enabled) {
        if (nodeEditorBtn_) nodeEditorBtn_->setVisible(false);
        if (routeNodeBtn_) routeNodeBtn_->setVisible(false);
    }
}

void MidiClipPanel::setContext(const Context& nextCtx) {
    const bool clipChanged = (ctx_.clipId != nextCtx.clipId || ctx_.hasClip != nextCtx.hasClip);
    const bool midiChanged = (ctx_.midi != nextCtx.midi);
    const bool instrumentChanged = (ctx_.layerInstrument != nextCtx.layerInstrument);
    const bool drumChanged = (ctx_.drumVoices != nextCtx.drumVoices);
    const bool playingChanged = (ctx_.isPlaying != nextCtx.isPlaying);
    const bool metaChanged =
        ctx_.layerIndex != nextCtx.layerIndex || ctx_.columnIndex != nextCtx.columnIndex ||
        ctx_.layerName != nextCtx.layerName || ctx_.clipName != nextCtx.clipName ||
        ctx_.visualLabel != nextCtx.visualLabel ||
        ctx_.isPureMidiClip != nextCtx.isPureMidiClip ||
        ctx_.isNodeGraphClip != nextCtx.isNodeGraphClip ||
        ctx_.hasClipGraph != nextCtx.hasClipGraph ||
        ctx_.nodeGraphHasMidiIn != nextCtx.nodeGraphHasMidiIn ||
        ctx_.hasClipInstrument != nextCtx.hasClipInstrument ||
        ctx_.clipInstrumentLabel != nextCtx.clipInstrumentLabel ||
        ctx_.clipMidiRoutesToLayer != nextCtx.clipMidiRoutesToLayer;
    if (clipChanged && previewActive_) {
        cancelPreview(true);
    }
    ctx_ = nextCtx;
    if (clipChanged || midiChanged || instrumentChanged || playingChanged || metaChanged)
        syncControlsFromData();
    if (clipChanged || instrumentChanged || metaChanged) syncMacroStrip();
    if (clipChanged || midiChanged || drumChanged || instrumentChanged) {
        canvas_->setClipState(ctx_.hasClip, ctx_.midi,
                              previewActive_ ? &previewData_ : nullptr, ctx_.drumVoices);
        if (clipChanged && ctx_.hasClip) {
            canvas_->centerOnNotes();
        }
        if (clipChanged || midiChanged || instrumentChanged)
            updateAutomatedMacroSliders(macroDisplayBeat_, false);
    }
}

void MidiClipPanel::setPlayheadBeat(double beat, bool playing) {
    if (ctx_.isPlaying != playing) {
        ctx_.isPlaying = playing;
        const QSignalBlocker b(playStopBtn_);
        playStopBtn_->setChecked(playing);
        playStopBtn_->setText(playing ? QStringLiteral("■") : QStringLiteral("▶"));
    }
    canvas_->setPlayhead(beat, playing);
    updateAutomatedMacroSliders(beat, false);
}

bool MidiClipPanel::activePreview(uint64_t& outClipId, core::MidiClipData& outPreviewData) const {
    if (!previewActive_ || !ctx_.hasClip || ctx_.clipId == 0) return false;
    outClipId = ctx_.clipId;
    outPreviewData = previewData_;
    return true;
}

void MidiClipPanel::cancelPreview(bool notify) {
    if (!previewActive_) return;
    previewActive_ = false;
    applyBtn_->setEnabled(false);
    canvas_->setClipState(ctx_.hasClip, ctx_.midi, nullptr, ctx_.drumVoices);
    statusLabel_->setText(
        ctx_.hasClip ? QStringLiteral("Clip: %1 notes").arg(ctx_.midi.notes.size())
                     : QStringLiteral("No clip selected"));
    if (notify && ctx_.hasClip && onLivePreviewChanged) {
        onLivePreviewChanged(ctx_.clipId, nullptr);
    }
}

void MidiClipPanel::syncMacroStrip() {
    const std::string& kind = ctx_.layerInstrument.kind;
    const core::MidiMacroBindingTable* table = core::midiMacroBindings(kind);
    const bool show = table != nullptr;
    if (macroScroll_) macroScroll_->setVisible(show);
    if (!show) {
        if (!activeEnvelopeKey_.empty()) setEnvelopeTarget(std::string());
        macroScroll_->setVisible(false);
        return;
    }

    syncingUi_ = true;
    const core::json& pj = ctx_.layerInstrument.params;
    for (size_t m = 0; m < macroSlots_.size(); ++m) {
        auto& slot = macroSlots_[m];
        const MacroBinding& b = (*table)[m];
        slot.binding = b;
        slot.nameLbl->setText(QLatin1String(b.label));
        float cur = b.defVal;
        if (pj.is_object() && pj.contains(b.key) && pj[b.key].is_number()) {
            cur = pj[b.key].get<float>();
        }
        cur = std::clamp(cur, b.minVal, b.maxVal);
        const float norm = core::midiMacroRealToNorm(b, cur);
        const QSignalBlocker sb(slot.slider);
        slot.slider->setEnabled(true);
        slot.slider->setValue(std::clamp(static_cast<int>(std::lround(norm * 1000.0f)), 0, 1000));
        slot.valLbl->setText(
            b.integer ? QString::number(static_cast<int>(std::lround(cur)))
                      : (cur >= 100.0f ? QString::number(static_cast<int>(std::lround(cur)))
                                       : QString::number(cur, 'f', 2)));
        slot.automated = false;
    }
    syncingUi_ = false;

    // Keep the envelope editing target valid if the instrument kind changed.
    if (!activeEnvelopeKey_.empty() &&
        core::midiMacroSlotIndex(kind, activeEnvelopeKey_) < 0) {
        activeEnvelopeKey_.clear();
    }
    refreshEnvelopeCanvasState();
    updateAutomatedMacroSliders(macroDisplayBeat_, false);
}

float MidiClipPanel::macroBaseNormForSlot(size_t slot) const {
    if (slot >= macroSlots_.size()) return 0.5f;
    const MacroBinding& b = macroSlots_[slot].binding;
    if (!b.key || !*b.key) return 0.5f;
    float cur = b.defVal;
    const core::json& pj = ctx_.layerInstrument.params;
    if (pj.is_object() && pj.contains(b.key) && pj[b.key].is_number())
        cur = pj[b.key].get<float>();
    return core::midiMacroRealToNorm(b, cur);
}

void MidiClipPanel::refreshEnvelopeCanvasState() {
    const core::MidiMacroBindingTable* table =
        core::midiMacroBindings(ctx_.layerInstrument.kind);
    int slot = -1;
    if (table && !activeEnvelopeKey_.empty())
        slot = core::midiMacroSlotIndex(ctx_.layerInstrument.kind, activeEnvelopeKey_);
    if (!table || slot < 0) {
        if (envMenuBtn_) envMenuBtn_->setChecked(false);
        if (envStatusLbl_) envStatusLbl_->setVisible(false);
        if (canvas_)
            canvas_->setEnvelopeEditing(false, std::string(), QString(),
                                        core::MidiMacroBinding{}, 0.5f);
        return;
    }
    const MacroBinding& b = (*table)[static_cast<size_t>(slot)];
    const QString label = QString::fromLatin1(b.label);
    if (canvas_)
        canvas_->setEnvelopeEditing(true, activeEnvelopeKey_, label, b,
                                    macroBaseNormForSlot(static_cast<size_t>(slot)));
    if (envMenuBtn_) envMenuBtn_->setChecked(true);
    if (envStatusLbl_) {
        envStatusLbl_->setText(
            QStringLiteral("ENV: %1").arg(label.toUpper()));
        envStatusLbl_->setToolTip(QStringLiteral(
            "Editing the per-clip %1 envelope in the piano roll. Click adds keyframes, drag "
            "moves, right-click deletes, Esc returns to note editing.")
                                      .arg(label));
        envStatusLbl_->setVisible(true);
    }
}

void MidiClipPanel::setEnvelopeTarget(const std::string& key) {
    std::string next = key;
    if (next.empty() ||
        core::midiMacroSlotIndex(ctx_.layerInstrument.kind, next) < 0) {
        next.clear();
    }
    activeEnvelopeKey_ = next;
    refreshEnvelopeCanvasState();
    updateAutomatedMacroSliders(macroDisplayBeat_, false);
    if (!activeEnvelopeKey_.empty() && canvas_) canvas_->setFocus();
}

void MidiClipPanel::updateAutomatedMacroSliders(double beat, bool forceResetManual) {
    macroDisplayBeat_ = beat;
    const core::MidiMacroBindingTable* table =
        core::midiMacroBindings(ctx_.layerInstrument.kind);
    if (!table) return;
    const bool prevSyncing = syncingUi_;
    syncingUi_ = true;
    for (size_t m = 0; m < macroSlots_.size(); ++m) {
        auto& slot = macroSlots_[m];
        const MacroBinding& b = (*table)[m];
        if (!b.key || !*b.key) continue;
        const core::MidiMacroEnvelope* env =
            ctx_.hasClip ? core::findMidiMacroEnvelope(ctx_.midi, b.key) : nullptr;
        const bool automated = env && !env->keyframes.empty();
        if (automated) {
            const float norm = core::midiMacroEnvelopeValue(*env, beat);
            const float real = core::midiMacroNormToReal(b, norm);
            const QSignalBlocker sb(slot.slider);
            slot.slider->setValue(
                std::clamp(static_cast<int>(std::lround(norm * 1000.0f)), 0, 1000));
            slot.slider->setEnabled(false);
            slot.valLbl->setText(
                b.integer ? QString::number(static_cast<int>(std::lround(real)))
                          : (real >= 100.0f
                                 ? QString::number(static_cast<int>(std::lround(real)))
                                 : QString::number(real, 'f', 2)));
            if (!slot.automated) {
                slot.automated = true;
                slot.nameLbl->setText(QStringLiteral("\u25cf %1").arg(QLatin1String(b.label)));
                ui::applyStoredStyle(slot.nameLbl,
                    QStringLiteral("color:#FFCE6B;font-size:10px;border:none;"));
            }
            slot.slider->setToolTip(QStringLiteral(
                "%1 is automated by this clip's Envelope Synth Macros curve at beat %2. "
                "Drag keyframes in the piano roll; clear the envelope from the Envelope "
                "Synth Macros menu to edit the shared layer value.")
                                        .arg(QString::fromLatin1(b.label))
                                        .arg(beat, 0, 'f', 2));
        } else if (slot.automated || forceResetManual) {
            const float baseNorm = macroBaseNormForSlot(m);
            const float real = core::midiMacroNormToReal(b, baseNorm);
            slot.automated = false;
            slot.slider->setEnabled(true);
            const QSignalBlocker sb(slot.slider);
            slot.slider->setValue(
                std::clamp(static_cast<int>(std::lround(baseNorm * 1000.0f)), 0, 1000));
            slot.valLbl->setText(
                b.integer ? QString::number(static_cast<int>(std::lround(real)))
                          : (real >= 100.0f
                                 ? QString::number(static_cast<int>(std::lround(real)))
                                 : QString::number(real, 'f', 2)));
            slot.nameLbl->setText(QLatin1String(b.label));
            ui::applyStoredStyle(slot.nameLbl,
                QStringLiteral("color:#9AA3B0;font-size:10px;border:none;"));
            slot.slider->setToolTip(QString());
        }
    }
    syncingUi_ = prevSyncing;
}

void MidiClipPanel::showMacroEnvelopeMenu() {
    const core::MidiMacroBindingTable* table =
        core::midiMacroBindings(ctx_.layerInstrument.kind);
    if (!table || !envMenuBtn_) return;

    QMenu menu(this);
    QAction* header = menu.addAction(QStringLiteral("Envelope Synth Macros"));
    header->setEnabled(false);
    menu.addSeparator();
    for (size_t m = 0; m < table->size(); ++m) {
        const MacroBinding& b = (*table)[m];
        const QString key = QString::fromLatin1(b.key);
        const core::MidiMacroEnvelope* env =
            ctx_.hasClip ? core::findMidiMacroEnvelope(ctx_.midi, b.key) : nullptr;
        const int points = env ? static_cast<int>(env->keyframes.size()) : 0;
        QString text = QString::fromLatin1(b.label);
        text += points > 0
                    ? QStringLiteral("  \u00b7  %1 keyframe%2")
                          .arg(points)
                          .arg(points == 1 ? QString() : QStringLiteral("s"))
                    : QStringLiteral("  \u00b7  (empty)");
        if (activeEnvelopeKey_ == b.key) text = QStringLiteral("\u25cf ") + text;
        QAction* act = menu.addAction(text);
        act->setCheckable(true);
        act->setChecked(activeEnvelopeKey_ == b.key);
        act->setEnabled(ctx_.hasClip);
        const std::string macroKey = b.key;
        connect(act, &QAction::triggered, this, [this, macroKey] {
            setEnvelopeTarget(macroKey);
        });
    }
    menu.addSeparator();

    QAction* clearActive = menu.addAction(QStringLiteral("Clear Active Macro Envelope"));
    clearActive->setEnabled(ctx_.hasClip && !activeEnvelopeKey_.empty());
    connect(clearActive, &QAction::triggered, this, [this] {
        if (!ctx_.hasClip || activeEnvelopeKey_.empty()) return;
        core::MidiClipData next = ctx_.midi;
        const std::string key = activeEnvelopeKey_;
        next.synth_macro_envelopes.erase(
            std::remove_if(next.synth_macro_envelopes.begin(),
                           next.synth_macro_envelopes.end(),
                           [&key](const core::MidiMacroEnvelope& e) { return e.key == key; }),
            next.synth_macro_envelopes.end());
        commitDirectEdit(next, true);
    });
    QAction* clearAll = menu.addAction(QStringLiteral("Clear All Synth Macro Envelopes"));
    clearAll->setEnabled(ctx_.hasClip && !ctx_.midi.synth_macro_envelopes.empty());
    connect(clearAll, &QAction::triggered, this, [this] {
        if (!ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.synth_macro_envelopes.clear();
        commitDirectEdit(next, true);
    });
    QAction* notesMode = menu.addAction(QStringLiteral("Notes Mode (Close Envelope Editor)"));
    notesMode->setEnabled(!activeEnvelopeKey_.empty());
    connect(notesMode, &QAction::triggered, this, [this] {
        setEnvelopeTarget(std::string());
    });

    menu.exec(envMenuBtn_->mapToGlobal(QPoint(0, envMenuBtn_->height())));
    envMenuBtn_->setChecked(!activeEnvelopeKey_.empty());
}

void MidiClipPanel::syncControlsFromData() {
    syncingUi_ = true;

    const QString layerTitle =
        ctx_.layerIndex >= 0
            ? (ctx_.layerName.empty()
                   ? QStringLiteral("Layer %1").arg(ctx_.layerIndex + 1)
                   : QString::fromStdString(ctx_.layerName))
            : QStringLiteral("No Layer");
    trackBadge_->setText(layerTitle);

    {
        const QSignalBlocker pb(playStopBtn_);
        playStopBtn_->setChecked(ctx_.isPlaying);
        playStopBtn_->setText(ctx_.isPlaying ? QStringLiteral("■") : QStringLiteral("▶"));
    }

    // Sync Layer Instrument Combo + MIDI Input/Output Controls
    {
        const QSignalBlocker b(instCombo_);
        if (ctx_.layerInstrument.kind == "vst" && !ctx_.layerInstrument.plugin_path.empty()) {
            const QString token =
                QStringLiteral("vst:") + QString::fromStdString(ctx_.layerInstrument.plugin_path);
            int idx = instCombo_->findData(token);
            if (idx < 0) {
                const QString disp = ctx_.layerInstrument.plugin_name.empty()
                                         ? QStringLiteral("VST Plugin")
                                         : QString::fromStdString(ctx_.layerInstrument.plugin_name);
                instCombo_->insertItem(instCombo_->count() - 1,
                                       QStringLiteral("VST: %1").arg(disp), token);
                idx = instCombo_->count() - 2;
            }
            instCombo_->setCurrentIndex(std::max(0, idx));
        } else {
            const QString kindStr =
                ctx_.layerInstrument.kind.empty()
                    ? QStringLiteral("none")
                    : QString::fromStdString(ctx_.layerInstrument.kind);
            const int idx = instCombo_->findData(kindStr);
            instCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
        }
    }
    const bool showChan = (ctx_.layerInstrument.kind == "vst");
    midiChanCombo_->setVisible(showChan);
    if (showChan) {
        const QSignalBlocker cb(midiChanCombo_);
        const int cIdx = midiChanCombo_->findData(ctx_.layerInstrument.midi_channel);
        midiChanCombo_->setCurrentIndex(cIdx >= 0 ? cIdx : 0);
    }
    {
        const QSignalBlocker b(midiOutCombo_);
        QString token = QStringLiteral("off");
        if (ctx_.layerInstrument.midi_out_enabled) {
            const std::string dev = ctx_.layerInstrument.midi_out_device;
            if (dev.empty() || dev == "default") {
                token = QStringLiteral("__default__");
            } else {
                token = QString::fromStdString(dev);
                if (midiOutCombo_->findData(token) < 0)
                    midiOutCombo_->addItem(
                        QStringLiteral("MIDI Out: %1").arg(token), token);
            }
        }
        const int idx = midiOutCombo_->findData(token);
        midiOutCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    {
        const QSignalBlocker b(midiOutChanCombo_);
        const int cIdx = midiOutChanCombo_->findData(
            std::clamp(ctx_.layerInstrument.midi_out_channel, 0, 16));
        midiOutChanCombo_->setCurrentIndex(cIdx >= 0 ? cIdx : 0);
        midiOutChanCombo_->setVisible(ctx_.layerInstrument.midi_out_enabled);
        midiOutChanCombo_->setEnabled(ctx_.layerInstrument.midi_out_enabled);
    }
    {
        const QSignalBlocker b(midiOutOffsetSpin_);
        midiOutOffsetSpin_->setValue(std::clamp(
            static_cast<int>(std::lround(ctx_.layerInstrument.midi_out_offset_ms)), -200, 200));
        midiOutOffsetSpin_->setVisible(ctx_.layerInstrument.midi_out_enabled);
        midiOutOffsetSpin_->setEnabled(ctx_.layerInstrument.midi_out_enabled);
    }

    vstGuiBtn_->setVisible(ctx_.layerInstrument.kind == "vst" &&
                           !ctx_.layerInstrument.plugin_path.empty());
    nodeEditorBtn_->setVisible(nodeEditorEnabled_ && ctx_.hasClip &&
                               (ctx_.isNodeGraphClip || ctx_.hasClipGraph));
    createClipBtn_->setVisible(!ctx_.hasClip && ctx_.layerIndex >= 0 && ctx_.columnIndex >= 0);
    visualMenuBtn_->setVisible(ctx_.hasClip);
    if (ctx_.hasClip) {
        visualMenuBtn_->setText(
            ctx_.isPureMidiClip
                ? QStringLiteral("+ Visual ▾")
                : QStringLiteral("Visual: %1 ▾")
                      .arg(ctx_.visualLabel.empty()
                               ? QStringLiteral("Active")
                               : QString::fromStdString(ctx_.visualLabel).left(14)));
    }
    routeNodeBtn_->setVisible(nodeEditorEnabled_ && ctx_.hasClip && ctx_.isNodeGraphClip &&
                              !ctx_.nodeGraphHasMidiIn);
    if (instrumentRouteLabel_) {
        if (ctx_.hasClip && ctx_.hasClipInstrument) {
            instrumentRouteLabel_->setText(
                QStringLiteral("Clip Instrument: %1%2")
                    .arg(QString::fromStdString(ctx_.clipInstrumentLabel))
                    .arg(ctx_.clipMidiRoutesToLayer
                             ? QStringLiteral(" + Layer Instrument (split)")
                             : QStringLiteral(" (layer route detached)")));
        } else if (ctx_.hasClip) {
            instrumentRouteLabel_->setText(
                QStringLiteral("MIDI routed to Layer Instrument: %1")
                    .arg(QString::fromStdString(
                        ctx_.layerInstrument.kind.empty() ? "none" : ctx_.layerInstrument.kind)));
        } else {
            instrumentRouteLabel_->setText(QString());
        }
    }
    muteMediaCheck_->setVisible(ctx_.hasClip && !ctx_.isPureMidiClip && !ctx_.isNodeGraphClip);

    const bool en = ctx_.hasClip;
    drawModeBtn_->setEnabled(en);
    pianoModeBtn_->setEnabled(en);
    drumModeBtn_->setEnabled(en);
    lengthCombo_->setEnabled(en);
    dupLoopBtn_->setEnabled(en);
    gridCombo_->setEnabled(en);
    keyCombo_->setEnabled(en);
    scaleCombo_->setEnabled(en);
    foldCheck_->setEnabled(en);
    zoomInBtn_->setEnabled(en);
    zoomOutBtn_->setEnabled(en);
    zoomFitBtn_->setEnabled(en);
    clearBtn_->setEnabled(en);

    if (en) {
        pianoModeBtn_->setChecked(ctx_.midi.view_mode == 0);
        drumModeBtn_->setChecked(ctx_.midi.view_mode == 1);

        // Preserve any custom imported `.mid` bar/beat length without truncating!
        {
            const QSignalBlocker lb(lengthCombo_);
            const double beats = std::max(1.0, static_cast<double>(ctx_.midi.length_beats));
            int foundIdx = -1;
            for (int i = 0; i < lengthCombo_->count(); ++i) {
                if (std::fabs(lengthCombo_->itemData(i).toDouble() - beats) < 0.05) {
                    foundIdx = i;
                    break;
                }
            }
            if (foundIdx < 0) {
                lengthCombo_->addItem(
                    QStringLiteral("%1 Bars").arg(beats / 4.0, 0, 'g', 3), beats);
                foundIdx = lengthCombo_->count() - 1;
            }
            lengthCombo_->setCurrentIndex(foundIdx);
        }

        const int gIdx = gridCombo_->findData(ctx_.midi.grid_division);
        if (gIdx >= 0) gridCombo_->setCurrentIndex(gIdx);

        keyCombo_->setCurrentIndex(std::clamp(ctx_.midi.scale_root, 0, 11));
        if (!ctx_.midi.scale_enabled) {
            scaleCombo_->setCurrentIndex(0);
        } else {
            const int sIdx = scaleCombo_->findData(ctx_.midi.scale_mode);
            scaleCombo_->setCurrentIndex(sIdx >= 0 ? sIdx : 2);
        }
        foldCheck_->setChecked(ctx_.midi.fold_scale);
        muteMediaCheck_->setChecked(ctx_.midi.mute_media_audio);
        if (!previewActive_ && !recordArmed_) {
            statusLabel_->setText(QStringLiteral("Clip: %1 notes").arg(ctx_.midi.notes.size()));
        }
    } else {
        statusLabel_->setText(QStringLiteral("Select or create a MIDI Clip"));
    }

    syncingUi_ = false;
}

void MidiClipPanel::commitDirectEdit(const core::MidiClipData& edited, bool pushUndo) {
    if (pushUndo) {
        ctx_.midi = edited;
        syncControlsFromData();
        canvas_->setClipState(ctx_.hasClip, ctx_.midi, nullptr, ctx_.drumVoices);
        updateAutomatedMacroSliders(macroDisplayBeat_, false);
    }
    // For live drags (pushUndo=false) the canvas already displays the working copy and the
    // model is updated through onCommitMidiClip. Skip the expensive full control/canvas
    // refresh per mouse move; the release commit (pushUndo=true) performs one sync.
    if (ctx_.clipId != 0 && onCommitMidiClip) {
        onCommitMidiClip(ctx_.clipId, pushUndo ? ctx_.midi : edited, pushUndo);
    }
}

void MidiClipPanel::rebuildToolParamsUi() {
    syncingUi_ = true;
    toolPickerCombo_->clear();
    partOrModeCombo_->clear();
    rateOrOctCombo_->clear();

    if (!toolKindTransform_) {
        toolPickerCombo_->addItem(QStringLiteral("Random Part (Bass / Pad / Melody)"));
        toolPickerCombo_->addItem(
            QStringLiteral("Random Drum Groove (%1 Genres)").arg(core::midiPartGenres().size()));
        toolPickerCombo_->addItem(QStringLiteral("Seed (Grow From Clip Motif)"));
        toolPickerCombo_->addItem(QStringLiteral("Euclidean (Pulses + Accents)"));
        toolPickerCombo_->addItem(QStringLiteral("Stacks (Chord Voicings)"));
        selectedGenTool_ = std::clamp(selectedGenTool_, 0, 4);
        toolPickerCombo_->setCurrentIndex(selectedGenTool_);

        const bool isPart = (selectedGenTool_ == 0);
        const bool isDrum = (selectedGenTool_ == 1);
        genreARow_->setVisible(isPart || isDrum);
        genreBRow_->setVisible(isPart || isDrum);
        mixRow_->setVisible(isPart || isDrum);
        if (bassStyleRow_) bassStyleRow_->setVisible(false);
        altBarsCheck_->setVisible(isDrum);
        genreARow_->setEnabled(true);
        genreBRow_->setEnabled(true);
        mixRow_->setEnabled(genreBCombo_->currentIndex() > 0);
        altBarsCheck_->setEnabled(genreBCombo_->currentIndex() > 0);

        if (isPart) {
            partOrModeLabel_->setText(QStringLiteral("Part"));
            partOrModeCombo_->addItems(
                {QStringLiteral("Bassline"), QStringLiteral("Pad (Voice-Led)"), QStringLiteral("Melody (Motif)")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            const bool customBass = bassStyleCombo_ && bassStyleCombo_->currentIndex() > 0;
            if (bassStyleRow_) bassStyleRow_->setVisible(true);
            genreARow_->setEnabled(!customBass);
            genreBRow_->setEnabled(!customBass);
            mixRow_->setEnabled(!customBass && genreBCombo_->currentIndex() > 0);
            densityTitleLabel_->setText(QStringLiteral("Density"));
            variationTitleLabel_->setText(QStringLiteral("Variation"));
            rateOrOctLabel_->setText(QStringLiteral("Octave"));
            rateOrOctCombo_->addItems({QStringLiteral("-1 Oct"), QStringLiteral("0 Oct"), QStringLiteral("+1 Oct")});
            rateOrOctCombo_->setCurrentIndex(1);
            rateOrOctCombo_->parentWidget()->setVisible(true);
            stepsRow_->setVisible(false);
        } else if (isDrum) {
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Density"));
            variationTitleLabel_->setText(QStringLiteral("Variation"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsRow_->setVisible(false);
        } else if (selectedGenTool_ == 2) {
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Pitch Var"));
            variationTitleLabel_->setText(QStringLiteral("Rhythm Var"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsTitleLabel_->setText(QStringLiteral("Range (st)"));
            stepsSlider_->setRange(4, 24);
            stepsSlider_->setValue(12);
            stepsRow_->setVisible(true);
        } else if (selectedGenTool_ == 3) {
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Pulses %"));
            variationTitleLabel_->setText(QStringLiteral("Accents %"));
            rateOrOctLabel_->setText(QStringLiteral("Rate"));
            rateOrOctCombo_->addItems({QStringLiteral("1/8"), QStringLiteral("1/16"), QStringLiteral("1/32")});
            rateOrOctCombo_->setCurrentIndex(1);
            rateOrOctCombo_->parentWidget()->setVisible(true);
            stepsTitleLabel_->setText(QStringLiteral("Steps"));
            stepsSlider_->setRange(3, 32);
            stepsSlider_->setValue(16);
            stepsRow_->setVisible(true);
        } else {
            partOrModeLabel_->setText(QStringLiteral("Voicing"));
            partOrModeCombo_->addItems({QStringLiteral("Close"), QStringLiteral("Open"),
                                        QStringLiteral("Drop 2"), QStringLiteral("Spread"),
                                        QStringLiteral("Power 1-5-8")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Vel Scale"));
            variationTitleLabel_->setText(QStringLiteral("Falloff"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsTitleLabel_->setText(QStringLiteral("Voices"));
            stepsSlider_->setRange(1, 4);
            stepsSlider_->setValue(2);
            stepsRow_->setVisible(true);
        }
    } else {
        toolPickerCombo_->addItem(QStringLiteral("Recombine (Pitch / Rhythm)"));
        toolPickerCombo_->addItem(QStringLiteral("Ornament (Grace / Trill / Roll)"));
        toolPickerCombo_->addItem(QStringLiteral("Arpeggiate Chords"));
        toolPickerCombo_->addItem(QStringLiteral("Connect (Passing Notes)"));
        toolPickerCombo_->addItem(QStringLiteral("Strum Chords"));
        toolPickerCombo_->addItem(QStringLiteral("Quantize + Swing + Humanize"));
        toolPickerCombo_->addItem(QStringLiteral("Velocity Shaper"));
        selectedTxTool_ = std::clamp(selectedTxTool_, 0, 6);
        toolPickerCombo_->setCurrentIndex(selectedTxTool_);

        genreARow_->setVisible(false);
        genreBRow_->setVisible(false);
        mixRow_->setVisible(false);
        if (bassStyleRow_) bassStyleRow_->setVisible(false);
        altBarsCheck_->setVisible(false);

        rateOrOctLabel_->setText(QStringLiteral("Rate"));
        rateOrOctCombo_->addItems({QStringLiteral("1/8"), QStringLiteral("1/16"), QStringLiteral("1/32")});
        rateOrOctCombo_->setCurrentIndex(1);
        rateOrOctCombo_->parentWidget()->setVisible(true);

        if (selectedTxTool_ == 0) {
            partOrModeLabel_->setText(QStringLiteral("Mode"));
            partOrModeCombo_->addItems(
                {QStringLiteral("Shuffle Pitch"), QStringLiteral("Shuffle Rhythm"),
                 QStringLiteral("Shuffle Both"), QStringLiteral("Rotate Pitch"),
                 QStringLiteral("Reverse Pitch"), QStringLiteral("Mirror Pitch"),
                 QStringLiteral("Reverse Time")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Amount"));
            variationTitleLabel_->setText(QStringLiteral("Rotate"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsTitleLabel_->setText(QStringLiteral("Chunk"));
            stepsSlider_->setRange(1, 8);
            stepsSlider_->setValue(1);
            stepsRow_->setVisible(true);
        } else if (selectedTxTool_ == 1) {
            partOrModeLabel_->setText(QStringLiteral("Type"));
            partOrModeCombo_->addItems({QStringLiteral("Grace Note"), QStringLiteral("Trill"),
                                        QStringLiteral("Mordent"), QStringLiteral("Turn"),
                                        QStringLiteral("Flam"), QStringLiteral("Roll / Ratchet")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Chance"));
            variationTitleLabel_->setText(QStringLiteral("Gate"));
            stepsRow_->setVisible(false);
        } else if (selectedTxTool_ == 2) {
            partOrModeLabel_->setText(QStringLiteral("Style"));
            partOrModeCombo_->addItems({QStringLiteral("Up"), QStringLiteral("Down"),
                                        QStringLiteral("Up-Down"), QStringLiteral("Converge"),
                                        QStringLiteral("Diverge"), QStringLiteral("Random"),
                                        QStringLiteral("Chord")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Gate"));
            variationTitleLabel_->setText(QStringLiteral("Spread"));
            stepsTitleLabel_->setText(QStringLiteral("Octaves"));
            stepsSlider_->setRange(1, 4);
            stepsSlider_->setValue(2);
            stepsRow_->setVisible(true);
        } else if (selectedTxTool_ == 3) {
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Fill %"));
            variationTitleLabel_->setText(QStringLiteral("Gate"));
            stepsTitleLabel_->setText(QStringLiteral("Max Steps"));
            stepsSlider_->setRange(1, 12);
            stepsSlider_->setValue(4);
            stepsRow_->setVisible(true);
        } else if (selectedTxTool_ == 4) {
            partOrModeLabel_->setText(QStringLiteral("Direction"));
            partOrModeCombo_->addItems({QStringLiteral("Up"), QStringLiteral("Down"),
                                        QStringLiteral("Alternate"), QStringLiteral("Center-Out"),
                                        QStringLiteral("Random")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Spread"));
            variationTitleLabel_->setText(QStringLiteral("Tension"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsRow_->setVisible(false);
        } else if (selectedTxTool_ == 5) {
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Strength"));
            variationTitleLabel_->setText(QStringLiteral("Swing"));
            stepsTitleLabel_->setText(QStringLiteral("Humanize"));
            stepsSlider_->setRange(0, 100);
            stepsSlider_->setValue(10);
            stepsRow_->setVisible(true);
        } else {
            partOrModeLabel_->setText(QStringLiteral("Curve"));
            partOrModeCombo_->addItems({QStringLiteral("Ramp Up"), QStringLiteral("Ramp Down"),
                                        QStringLiteral("Sine Wave"), QStringLiteral("Triangle"),
                                        QStringLiteral("Random"), QStringLiteral("Downbeat Accent")});
            partOrModeCombo_->setCurrentIndex(2);
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Blend"));
            variationTitleLabel_->setText(QStringLiteral("Humanize"));
            stepsRow_->setVisible(false);
        }
    }

    mixValLabel_->setText(QStringLiteral("%1%").arg(mixSlider_->value()));
    densityValLabel_->setText(QStringLiteral("%1%").arg(densitySlider_->value()));
    variationValLabel_->setText(QStringLiteral("%1%").arg(variationSlider_->value()));
    stepsValLabel_->setText(QString::number(stepsSlider_->value()));
    syncingUi_ = false;
}

void MidiClipPanel::runToolPreview() {
    if (!ctx_.hasClip) {
        if (!toolKindTransform_ && ctx_.layerIndex >= 0 && ctx_.columnIndex >= 0 &&
            onCreateMidiClip) {
            core::MidiClipData init;
            init.view_mode = (selectedGenTool_ == 1) ? 1 : 0;
            const std::string suggested =
                (selectedGenTool_ == 1) ? std::string("drum_player") : std::string("poly_synth");
            onCreateMidiClip(ctx_.layerIndex, ctx_.columnIndex, init, suggested);
        }
        if (!ctx_.hasClip) return;
    }

    previewData_ = ctx_.midi;
    const double len = std::max(1.0, static_cast<double>(ctx_.midi.length_beats));
    const double den = densitySlider_->value() / 100.0;
    const double var = variationSlider_->value() / 100.0;
    const auto sel = canvas_->selectedIndices();

    std::vector<core::MidiClipNote> generated;

    if (!toolKindTransform_ && selectedGenTool_ == 0) {
        core::MidiPartGenOptions opts;
        opts.part = static_cast<core::MidiPartKind>(std::clamp(partOrModeCombo_->currentIndex(), 0, 2));
        opts.genre_a = genreACombo_->currentData().toString().toStdString();
        opts.genre_b = genreBCombo_->currentData().toString().toStdString();
        opts.mix = mixSlider_->value() / 100.0;
        if (opts.part == core::MidiPartKind::Bassline && bassStyleCombo_) {
            opts.bass_style = bassStyleCombo_->currentData().toString().toStdString();
        }
        opts.root = ctx_.midi.scale_root;
        opts.scale_index = ctx_.midi.scale_enabled ? ctx_.midi.scale_mode : 1;
        opts.density = den;
        opts.variation = var;
        opts.octave = std::clamp(rateOrOctCombo_->currentIndex() - 1, -1, 1);
        generated = core::generateMidiPart(len, 4, opts, toolSeed_);

        if (toolBlend_ == core::MidiClipBlend::Add) {
            auto merged = ctx_.midi.notes;
            merged.insert(merged.end(), generated.begin(), generated.end());
            previewData_.notes = core::deoverlapMidiClipNotes(merged, len);
        } else {
            previewData_.notes = std::move(generated);
        }
        previewData_.view_mode = 0;
    } else if (!toolKindTransform_ && selectedGenTool_ == 1) {
        core::DrumPatternGenOptions opts;
        opts.genre_a = genreACombo_->currentData().toString().toStdString();
        opts.genre_b = genreBCombo_->currentData().toString().toStdString();
        opts.mix = mixSlider_->value() / 100.0;
        opts.alternate_bars = altBarsCheck_->isChecked();
        opts.density = den;
        opts.variation = var;
        generated = core::generateDrumPattern(ctx_.drumVoices, len, 4, opts, toolSeed_);

        if (toolBlend_ == core::MidiClipBlend::Add) {
            auto merged = ctx_.midi.notes;
            merged.insert(merged.end(), generated.begin(), generated.end());
            previewData_.notes = core::deoverlapMidiClipNotes(merged, len);
        } else {
            previewData_.notes = std::move(generated);
        }
        previewData_.view_mode = 1;
    } else {
        core::MidiClipToolId tid = core::MidiClipToolId::GenSeed;
        if (!toolKindTransform_) {
            if (selectedGenTool_ == 2) tid = core::MidiClipToolId::GenSeed;
            else if (selectedGenTool_ == 3) tid = core::MidiClipToolId::GenEuclidean;
            else tid = core::MidiClipToolId::GenStacks;
        } else {
            static constexpr core::MidiClipToolId kTxMap[7] = {
                core::MidiClipToolId::TxRecombine,
                core::MidiClipToolId::TxOrnament,
                core::MidiClipToolId::TxArpeggiate,
                core::MidiClipToolId::TxConnect,
                core::MidiClipToolId::TxStrum,
                core::MidiClipToolId::TxQuantize,
                core::MidiClipToolId::TxVelocityShaper,
            };
            tid = kTxMap[std::clamp(selectedTxTool_, 0, 6)];
        }

        core::MidiClipToolParams tp;
        tp.mode = std::max(0, partOrModeCombo_->currentIndex());
        const int rIdx = rateOrOctCombo_->currentIndex();
        tp.rate = (rIdx == 0) ? 0.5 : (rIdx == 2) ? 0.125 : 0.25;
        tp.amount = den;
        tp.secondary = var;
        tp.steps = stepsSlider_->value();
        tp.pulses = (tid == core::MidiClipToolId::GenEuclidean)
                        ? std::max(1, static_cast<int>(std::lround(den * tp.steps)))
                        : tp.steps;
        tp.rotation = static_cast<int>(std::lround((var - 0.5) * 8.0));
        tp.pitch = (ctx_.midi.view_mode == 1 && !ctx_.drumVoices.empty())
                       ? ctx_.drumVoices.front().note
                       : (48 + ctx_.midi.scale_root);
        tp.gate = (tid == core::MidiClipToolId::TxQuantize)
                      ? (1.0 - stepsSlider_->value() / 100.0)
                      : std::clamp(0.4 + var, 0.15, 1.4);
        tp.in_scale = ctx_.midi.scale_enabled;

        core::MidiClipToolContext tctx;
        tctx.length_beats = len;
        tctx.grid_beats = 1.0 / std::max(1, ctx_.midi.grid_division);
        tctx.scale_on = ctx_.midi.scale_enabled;
        tctx.scale_root = ctx_.midi.scale_root;
        tctx.scale_index = ctx_.midi.scale_mode;
        tctx.seed = toolSeed_;

        previewData_.notes =
            core::applyMidiClipTool(tid, ctx_.midi.notes, sel, tp, tctx, toolBlend_);
    }

    previewActive_ = true;
    applyBtn_->setEnabled(!previewData_.notes.empty());
    canvas_->setClipState(true, ctx_.midi, &previewData_, ctx_.drumVoices);
    canvas_->centerOnNotes();

    statusLabel_->setText(QStringLiteral("Preview: %1 notes (was %2) — audible live")
                              .arg(previewData_.notes.size())
                              .arg(ctx_.midi.notes.size()));
    if (onLivePreviewChanged) {
        onLivePreviewChanged(ctx_.clipId, &previewData_);
    }
}

void MidiClipPanel::applyToolPreview() {
    if (!previewActive_ || !ctx_.hasClip) return;
    const core::MidiClipData committed = previewData_;
    previewActive_ = false;
    applyBtn_->setEnabled(false);
    if (onLivePreviewChanged) onLivePreviewChanged(ctx_.clipId, nullptr);
    commitDirectEdit(committed, true);
    statusLabel_->setText(
        QStringLiteral("Applied %1 notes (1 Undo step)").arg(committed.notes.size()));
}

void MidiClipPanel::surpriseTool() {
    static std::mt19937 sRng{std::random_device{}()};
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    syncingUi_ = true;
    if (!toolKindTransform_ && (selectedGenTool_ == 0 || selectedGenTool_ == 1)) {
        const int gCount = genreACombo_->count();
        if (gCount > 0) {
            const int a = static_cast<int>(sRng() % static_cast<uint32_t>(gCount));
            genreACombo_->setCurrentIndex(a);
            if (gCount > 1 && u01(sRng) < 0.65) {
                int b = static_cast<int>(sRng() % static_cast<uint32_t>(gCount - 1));
                if (b >= a) ++b;
                genreBCombo_->setCurrentIndex(b + 1);
            } else {
                genreBCombo_->setCurrentIndex(0);
            }
        }
        mixSlider_->setValue(35 + static_cast<int>(u01(sRng) * 35.0));
        if (selectedGenTool_ == 0 && partOrModeCombo_->currentIndex() == 0 &&
            bassStyleCombo_ && bassStyleCombo_->count() > 0) {
            // Bassline Surprise: mostly choose one of the 8 kick/bass styles, sometimes
            // fall back to the genre A/B blend.
            const int styleCount = bassStyleCombo_->count();
            const int styleIdx = (u01(sRng) < 0.85)
                                     ? 1 + static_cast<int>(sRng() %
                                                            static_cast<uint32_t>(styleCount - 1))
                                     : 0;
            bassStyleCombo_->setCurrentIndex(styleIdx);
        }
    }
    densitySlider_->setValue(38 + static_cast<int>(u01(sRng) * 42.0));
    variationSlider_->setValue(18 + static_cast<int>(u01(sRng) * 45.0));
    toolSeed_ = (sRng() % 9998u) + 1u;
    seedLabel_->setText(QStringLiteral("SEED #%1").arg(toolSeed_));
    const bool isBass = !toolKindTransform_ && selectedGenTool_ == 0 &&
                        partOrModeCombo_->currentIndex() == 0;
    const bool customBass = isBass && bassStyleCombo_ && bassStyleCombo_->currentIndex() > 0;
    if (bassStyleRow_) bassStyleRow_->setVisible(isBass);
    if (genreARow_) genreARow_->setEnabled(!customBass);
    if (genreBRow_) genreBRow_->setEnabled(!customBass);
    if (mixRow_) mixRow_->setEnabled(!customBass && genreBCombo_->currentIndex() > 0);
    syncingUi_ = false;
    runToolPreview();
}

QPixmap MidiClipPanel::renderPoster(const core::MidiClipData& data, int width, int height) {
    QImage img(width, height, QImage::Format_ARGB32_Premultiplied);
    img.fill(ui::themedColor("#101318"));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    const double loop = std::max(1.0, static_cast<double>(data.length_beats));
    const int padX = 8, padY = 16;
    const int areaW = std::max(10, width - padX * 2);
    const int areaH = std::max(10, height - padY - 10);

    const int bars = std::clamp(static_cast<int>(std::round(loop / 4.0)), 1, 16);
    p.setPen(ui::themedColor("#1E242E"));
    for (int b = 0; b <= bars; ++b) {
        const int x = padX + (areaW * b) / bars;
        p.drawLine(x, padY, x, padY + areaH);
    }

    QFont f = p.font();
    f.setPixelSize(9);
    f.setBold(true);
    p.setFont(f);
    p.setPen(data.view_mode == 1 ? ui::themedColor("#FF9F0A") : ui::themedColor("#80FFD2"));
    const QString headerTitle =
        data.view_mode == 1
            ? QStringLiteral("MIDI DRUM · %1B").arg(bars)
            : (!data.scale_enabled
                   ? QStringLiteral("MIDI · Chromatic · %1B").arg(bars)
                   : QStringLiteral("MIDI · %1 %2")
                         .arg(QLatin1String(core::midiClipKeyName(data.scale_root)))
                         .arg(QLatin1String(core::midiClipScaleName(data.scale_mode))));
    p.drawText(QRect(padX, 2, areaW, 13), Qt::AlignLeft | Qt::AlignVCenter, headerTitle);

    if (data.notes.empty()) {
        p.setPen(ui::themedColor("#596270"));
        p.drawText(QRect(padX, padY, areaW, areaH), Qt::AlignCenter, QStringLiteral("Empty Clip"));
        return QPixmap::fromImage(img);
    }

    int minP = 127, maxP = 0;
    for (const auto& n : data.notes) {
        minP = std::min(minP, n.pitch);
        maxP = std::max(maxP, n.pitch);
    }
    const int spanP = std::max(6, maxP - minP + 1);
    const double noteH = std::clamp(static_cast<double>(areaH) / spanP, 2.2, 6.5);

    p.setPen(Qt::NoPen);
    for (const auto& n : data.notes) {
        const double x0 = padX + (n.start / loop) * areaW;
        const double nw = std::max(2.5, (n.length / loop) * areaW - 0.8);
        const double normY = 1.0 - static_cast<double>(n.pitch - minP) / std::max(1, spanP - 1);
        const double y0 = padY + normY * (areaH - noteH);
        QColor c = (data.view_mode == 1) ? ui::themedColor("#FF9F0A") : ui::themedColor("#80FFD2");
        c.setAlphaF((0.45f + 0.55f * n.velocity) * std::clamp(n.chance, 0.35f, 1.0f));
        p.setBrush(c);
        p.drawRoundedRect(QRectF(x0, y0, nw, noteH), 1.2, 1.2);
    }

    return QPixmap::fromImage(img);
}

} // namespace rona::ui
