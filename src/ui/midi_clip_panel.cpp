#include "ui/midi_clip_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <unordered_set>

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "platform/vst_host.h"

namespace rona::ui {

// ============================================================================
// MidiRollCanvas: Interactive Piano Roll + Drum Step Grid + Velocity Lane
// ============================================================================

class MidiRollCanvas final : public QWidget {
public:
    explicit MidiRollCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(190);
        rebuildPitchRows();
    }

    void setClipState(bool hasClip, const core::MidiClipData& sourceData,
                      const core::MidiClipData* previewOrNull,
                      const std::vector<core::DrumPadVoice>& drumVoices) {
        hasClip_ = hasClip;
        baseData_ = sourceData;
        previewActive_ = (previewOrNull != nullptr);
        shownData_ = previewOrNull ? *previewOrNull : sourceData;
        drumVoices_ = drumVoices.empty() ? core::defaultDrumPadVoices(false) : drumVoices;
        rebuildPitchRows();
        computeGhostMask();
        // Prune out-of-range selections
        for (auto it = selection_.begin(); it != selection_.end();) {
            if (*it >= shownData_.notes.size()) it = selection_.erase(it);
            else ++it;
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

    void setPlayhead(double beat, bool playing) {
        if (!playing && !playheadActive_) return;
        if (playing && playheadActive_ && std::fabs(playheadBeat_ - beat) < 0.015) return;
        playheadBeat_ = beat;
        playheadActive_ = playing;
        update();
    }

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

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(rect(), QColor("#0F1114"));

        if (!hasClip_) {
            p.setRenderHint(QPainter::Antialiasing, true);
            const QRect box = rect().adjusted(24, 18, -24, -18);
            p.setPen(QPen(QColor("#2A3038"), 1.2, Qt::DashLine));
            p.setBrush(QColor("#14171B"));
            p.drawRoundedRect(box, 6, 6);
            QFont f = p.font();
            f.setPixelSize(13);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor("#80FFD2"));
            p.drawText(box.adjusted(0, -14, 0, 0), Qt::AlignCenter,
                       QStringLiteral("+ Click Here to Create a DAW MIDI Clip on This Slot"));
            f.setPixelSize(11);
            f.setBold(false);
            p.setFont(f);
            p.setPen(QColor("#7D8590"));
            p.drawText(box.adjusted(0, 18, 0, 0), Qt::AlignCenter,
                       QStringLiteral("1 Layer = 1 Instrument / VST Track · Multiple MIDI Clips per Layer · No Node Editor Required"));
            return;
        }

        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = isDrum ? 104 : 46;
        const int gridLeft = keyW;
        const int gridW = std::max(40, width() - gridLeft);
        const int rollTop = kRulerH;
        const int velTop = std::max(rollTop + 40, height() - kVelLaneH);
        const int rollH = velTop - rollTop;
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        const double stepBeats = gridStepBeats();

        const int visRows = std::max(1, rollH / rowH_);
        const int maxTop = std::max(0, static_cast<int>(rows_.size()) - visRows);
        topRowIdx_ = std::clamp(topRowIdx_, 0, maxTop);

        // 1. Top Bar / Beat Ruler
        p.fillRect(QRect(0, 0, width(), kRulerH), QColor("#16191E"));
        p.setPen(QColor("#282D35"));
        p.drawLine(0, kRulerH - 1, width(), kRulerH - 1);
        QFont rf = p.font();
        rf.setPixelSize(9);
        rf.setBold(true);
        p.setFont(rf);

        const int totalBeats = std::max(1, static_cast<int>(std::ceil(loopBeats)));
        for (int b = 0; b <= totalBeats; ++b) {
            const int x = gridLeft + static_cast<int>(std::lround((b / loopBeats) * gridW));
            const bool isBar = (b % 4 == 0);
            p.setPen(isBar ? QColor("#495260") : QColor("#292E36"));
            p.drawLine(x, isBar ? 2 : 10, x, kRulerH - 1);
            if (isBar && b < totalBeats) {
                p.setPen(QColor("#A3ACB9"));
                p.drawText(QRect(x + 4, 0, 44, kRulerH), Qt::AlignLeft | Qt::AlignVCenter,
                           QStringLiteral("%1").arg(b / 4 + 1));
            } else if (!isBar && gridW / totalBeats >= 34 && b < totalBeats) {
                p.setPen(QColor("#616975"));
                p.drawText(QRect(x + 3, 0, 36, kRulerH), Qt::AlignLeft | Qt::AlignVCenter,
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

            // Row background
            QColor rowBg;
            if (isDrum) {
                rowBg = (vis % 2 == 0) ? QColor("#14171C") : QColor("#111418");
            } else if (isRoot && shownData_.scale_enabled) {
                rowBg = QColor("#182224");
            } else if (!inScale) {
                rowBg = QColor("#0C0E11");
            } else {
                rowBg = kBlackKey[pc] ? QColor("#121519") : QColor("#161A1F");
            }
            p.fillRect(QRect(gridLeft, y, gridW, h), rowBg);
            p.setPen(isRoot && !isDrum ? QColor("#243638") : QColor("#1D2128"));
            p.drawLine(gridLeft, y + h - 1, width(), y + h - 1);

            // Left Piano Key or Drum Pad Header
            const QRect keyRect(0, y, keyW - 1, h);
            const bool auditioned = (auditionPitch_ == pitch);
            if (isDrum) {
                p.fillRect(keyRect, auditioned ? QColor("#24483E") : QColor("#181C22"));
                p.setPen(QColor("#262B34"));
                p.drawLine(0, y + h - 1, keyW - 1, y + h - 1);
                p.setPen(auditioned ? QColor("#80FFD2") : QColor("#C6CDD7"));
                rf.setPixelSize(9);
                rf.setBold(false);
                p.setFont(rf);
                const QString padLabel = drumLabelForPitch(pitch);
                p.drawText(keyRect.adjusted(6, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, padLabel);
            } else {
                const bool black = kBlackKey[pc];
                p.fillRect(keyRect, auditioned ? QColor("#80FFD2")
                                    : black    ? QColor("#181B20")
                                               : QColor("#2A2F37"));
                p.setPen(QColor("#111317"));
                p.drawLine(0, y + h - 1, keyW - 1, y + h - 1);
                if (pc == 0 || isRoot || h >= 13) {
                    rf.setPixelSize(8);
                    rf.setBold(pc == 0 || isRoot);
                    p.setFont(rf);
                    p.setPen(auditioned ? QColor("#0B0D10")
                             : isRoot   ? QColor("#80FFD2")
                             : black    ? QColor("#8D95A2")
                                        : QColor("#DCE2EC"));
                    const int oct = (pitch / 12) - 1;
                    p.drawText(keyRect.adjusted(4, 0, -3, 0), Qt::AlignRight | Qt::AlignVCenter,
                               QStringLiteral("%1%2")
                                   .arg(QLatin1String(core::midiClipKeyName(pc)))
                                   .arg(oct));
                }
            }
        }
        p.setPen(QColor("#2A3039"));
        p.drawLine(keyW - 1, 0, keyW - 1, height());

        // 3. Vertical Beat & Grid Subdivision Lines
        const int totalSubSteps =
            std::clamp(static_cast<int>(std::lround(loopBeats / stepBeats)), 1, 256);
        for (int s = 1; s < totalSubSteps; ++s) {
            const double beat = s * stepBeats;
            const int x = gridLeft + static_cast<int>(std::lround((beat / loopBeats) * gridW));
            const bool isBar = std::fabs(std::fmod(beat, 4.0)) < 1e-4;
            const bool isBeat = std::fabs(std::fmod(beat, 1.0)) < 1e-4;
            p.setPen(isBar ? QColor("#363E4A") : isBeat ? QColor("#252B34") : QColor("#1A1E24"));
            p.drawLine(x, rollTop, x, velTop);
        }

        // 4. Velocity Lane Background
        p.fillRect(QRect(0, velTop, width(), height() - velTop), QColor("#121519"));
        p.setPen(QColor("#2A3038"));
        p.drawLine(0, velTop, width(), velTop);
        rf.setPixelSize(8);
        rf.setBold(true);
        p.setFont(rf);
        p.setPen(QColor("#6E7785"));
        p.drawText(QRect(4, velTop + 2, keyW - 8, 14), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("VEL"));

        // 5. Notes & Velocity Stalks
        p.setRenderHint(QPainter::Antialiasing, true);
        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            const core::MidiClipNote& n = shownData_.notes[i];
            const bool sel = selection_.count(i) > 0;
            const bool ghost = (i < ghostMask_.size() && ghostMask_[i]);

            const int x0 =
                gridLeft + static_cast<int>(std::lround((n.start / loopBeats) * gridW));
            const int x1 = gridLeft + static_cast<int>(std::lround(
                                          ((n.start + n.length) / loopBeats) * gridW));
            const int nw = std::max(isDrum ? 8 : 5, x1 - x0 - 1);

            // Velocity stalk (always drawn even if note row is scrolled off)
            const int velAreaH = std::max(10, height() - velTop - 6);
            const int stalkH = std::max(3, static_cast<int>(std::lround(n.velocity * velAreaH)));
            const int stalkY = height() - 3 - stalkH;
            QColor velCol = ghost ? QColor("#FFBD4A")
                            : sel ? QColor("#FFFFFF")
                                  : QColor("#80FFD2");
            velCol.setAlphaF(0.45f + 0.55f * n.velocity);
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

            QColor fill = isDrum ? QColor("#FF9F0A") : QColor("#53D8B2");
            if (ghost) fill = QColor("#E5A93B");
            fill = fill.darker(static_cast<int>(145 - n.velocity * 50));
            if (sel) fill = QColor("#9CFFE0");

            if (ghost) {
                // Nota-style preview ghost outline: translucent wash + crisp bright border
                QColor wash = fill;
                wash.setAlpha(150);
                p.setBrush(wash);
                p.setPen(QPen(QColor("#FFD479"), 1.6));
            } else {
                p.setBrush(fill);
                p.setPen(QPen(sel ? QColor("#FFFFFF") : QColor("#0B0E11"), sel ? 1.5 : 0.9));
            }
            p.drawRoundedRect(nRect, isDrum ? 3.0 : 2.2, isDrum ? 3.0 : 2.2);
        }

        // 6. Rubber-band Marquee Selection
        if (dragMode_ == DragMode::Marquee) {
            const QRect mRect = QRect(dragStartPos_, dragCurPos_).normalized();
            p.setPen(QPen(QColor("#80FFD2"), 1.1, Qt::DashLine));
            p.setBrush(QColor(128, 255, 210, 32));
            p.drawRect(mRect);
        }

        // 7. Live Moving Playhead
        if (playheadActive_ && loopBeats > 0.0) {
            const double wrapped = std::fmod(std::max(0.0, playheadBeat_), loopBeats);
            const int px =
                gridLeft + static_cast<int>(std::lround((wrapped / loopBeats) * gridW));
            p.setPen(QPen(QColor("#80FFD2"), 1.6));
            p.drawLine(px, 0, px, height());
            QPainterPath tri;
            tri.moveTo(px - 4.5, 0.0);
            tri.lineTo(px + 4.5, 0.0);
            tri.lineTo(px, 7.0);
            tri.closeSubpath();
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#80FFD2"));
            p.drawPath(tri);
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        setFocus();
        if (!hasClip_) {
            if (e->button() == Qt::LeftButton && onCreateRequested) onCreateRequested();
            return;
        }

        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = isDrum ? 104 : 46;
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        const QPoint pos = e->pos();

        // 1. Left Piano Key / Drum Pad Live Audition
        if (pos.x() < keyW && pos.y() >= kRulerH && pos.y() < velTop) {
            const int pitch = pitchAtY(pos.y());
            if (pitch >= 0) {
                auditionPitch_ = pitch;
                dragMode_ = DragMode::KeyAudition;
                if (onAudition) onAudition(pitch, 0.88f, true);
                update();
            }
            return;
        }

        // 2. Velocity Lane Sculpting
        if (pos.x() >= keyW && pos.y() >= velTop && e->button() == Qt::LeftButton) {
            dragMode_ = DragMode::VelocitySweep;
            workingData_ = shownData_;
            applyVelocityAtPoint(pos);
            return;
        }

        if (pos.x() < keyW || pos.y() < kRulerH || pos.y() >= velTop) return;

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
            if (!selection_.count(idx)) {
                selection_.clear();
                selection_.insert(idx);
                if (onSelectionChanged) onSelectionChanged();
            }
            workingData_ = shownData_;
            origDragNotes_ = workingData_.notes;
            dragAnchorBeat_ = beatAtX(pos.x());
            dragAnchorPitch_ = pitchAtY(pos.y());
            dragNoteIdx_ = hitIdx;
            dragMode_ = (hitRightEdge && !isDrum) ? DragMode::ResizeNote : DragMode::MoveNotes;
            if (onAudition) {
                const auto& n = workingData_.notes[idx];
                auditionPitch_ = n.pitch;
                onAudition(n.pitch, n.velocity, true);
            }
            update();
            return;
        }

        // Empty roll space: Shift+Drag starts Marquee selection; plain click places a new note!
        if (e->modifiers() & Qt::ShiftModifier) {
            dragMode_ = DragMode::Marquee;
            dragStartPos_ = pos;
            dragCurPos_ = pos;
            selection_.clear();
            if (onSelectionChanged) onSelectionChanged();
            update();
            return;
        }

        // Place new quantized note (or toggle cell in Drum Grid)
        const int pitch = pitchAtY(pos.y());
        if (pitch < 0) return;
        const double step = gridStepBeats();
        const double rawBeat = beatAtX(pos.x());
        const double snappedStart =
            (e->modifiers() & Qt::AltModifier)
                ? std::max(0.0, rawBeat)
                : std::max(0.0, std::floor(rawBeat / step) * step);
        if (snappedStart >= shownData_.length_beats - 1e-5) return;

        workingData_ = shownData_;
        core::MidiClipNote created;
        created.pitch = pitch;
        created.start = snappedStart;
        created.length = isDrum ? 0.25 : step;
        created.velocity = (e->modifiers() & Qt::ControlModifier) ? 1.0f : 0.82f;
        workingData_.notes.push_back(created);
        workingData_.notes = core::deoverlapMidiClipNotes(workingData_.notes, workingData_.length_beats);

        // Select newly placed note & allow immediate right-drag to extend length!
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
        dragMode_ = (!isDrum && newIdx >= 0) ? DragMode::ResizeNote : DragMode::None;
        if (onAudition) {
            auditionPitch_ = pitch;
            onAudition(pitch, created.velocity, true);
        }
        if (onNotesEdited) onNotesEdited(workingData_, dragMode_ == DragMode::None);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!hasClip_) return;
        const QPoint pos = e->pos();
        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = isDrum ? 104 : 46;
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);

        if (dragMode_ == DragMode::None) {
            bool rightEdge = false;
            const int hit = (pos.x() >= keyW && pos.y() >= kRulerH && pos.y() < velTop)
                                ? noteAtPoint(pos, rightEdge)
                                : -1;
            if (hit >= 0 && rightEdge && !isDrum) setCursor(Qt::SizeHorCursor);
            else if (hit >= 0) setCursor(Qt::OpenHandCursor);
            else setCursor(Qt::ArrowCursor);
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

        if (dragMode_ == DragMode::VelocitySweep) {
            applyVelocityAtPoint(pos);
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
            const double dBeat = (e->modifiers() & Qt::AltModifier)
                                     ? dBeatRaw
                                     : std::round(dBeatRaw / step) * step;
            const int curPitch = pitchAtY(pos.y());
            const int dPitch = (curPitch >= 0 && dragAnchorPitch_ >= 0)
                                   ? (curPitch - dragAnchorPitch_)
                                   : 0;

            workingData_.notes = origDragNotes_;
            for (size_t idx : selection_) {
                if (idx >= workingData_.notes.size()) continue;
                auto& n = workingData_.notes[idx];
                n.start = std::clamp(n.start + dBeat, 0.0,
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
            newEnd = std::clamp(newEnd, n.start + ((e->modifiers() & Qt::AltModifier) ? 0.0625 : step),
                                static_cast<double>(workingData_.length_beats));
            n.length = std::max(0.03125, newEnd - n.start);
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
        }
    }

    void mouseReleaseEvent(QMouseEvent*) override {
        if (auditionPitch_ >= 0) {
            if (onAudition) onAudition(auditionPitch_, 0.0f, false);
            auditionPitch_ = -1;
        }
        if (dragMode_ == DragMode::MoveNotes || dragMode_ == DragMode::ResizeNote ||
            dragMode_ == DragMode::VelocitySweep) {
            workingData_.notes =
                core::deoverlapMidiClipNotes(workingData_.notes, workingData_.length_beats);
            if (onNotesEdited) onNotesEdited(workingData_, true);
        }
        dragMode_ = DragMode::None;
        dragNoteIdx_ = -1;
        update();
    }

    void wheelEvent(QWheelEvent* e) override {
        if (!hasClip_) return;
        const int delta = e->angleDelta().y();
        if (e->modifiers() & Qt::ControlModifier) {
            rowH_ = std::clamp(rowH_ + (delta > 0 ? 2 : -2), 9, 26);
        } else {
            const int step = (delta > 0) ? -3 : 3;
            const int visRows =
                std::max(1, (height() - kRulerH - kVelLaneH) / std::max(8, rowH_));
            topRowIdx_ = std::clamp(topRowIdx_ + step, 0,
                                    std::max(0, static_cast<int>(rows_.size()) - visRows));
        }
        update();
        e->accept();
    }

    void keyPressEvent(QKeyEvent* e) override {
        if (!hasClip_) return;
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
        if (e->key() == Qt::Key_A && (e->modifiers() & Qt::ControlModifier)) {
            selection_.clear();
            for (size_t i = 0; i < shownData_.notes.size(); ++i) selection_.insert(i);
            if (onSelectionChanged) onSelectionChanged();
            update();
            e->accept();
            return;
        }
        QWidget::keyPressEvent(e);
    }

private:
    static constexpr int kRulerH = 20;
    static constexpr int kVelLaneH = 38;

    enum class DragMode { None, KeyAudition, MoveNotes, ResizeNote, VelocitySweep, Marquee };

    double gridStepBeats() const {
        const int div = std::max(1, shownData_.grid_division);
        return 1.0 / static_cast<double>(div);
    }

    void rebuildPitchRows() {
        rows_.clear();
        if (shownData_.view_mode == 1) {
            // Drum Grid: top-to-bottom rows from drumVoices_ (plus any extra pitches present in clip)
            std::unordered_set<int> seen;
            for (auto it = drumVoices_.rbegin(); it != drumVoices_.rend(); ++it) {
                if (seen.insert(it->note).second) rows_.push_back(it->note);
            }
            for (const auto& n : shownData_.notes) {
                if (seen.insert(n.pitch).second) rows_.push_back(n.pitch);
            }
            rowH_ = std::clamp(rowH_, 15, 24);
            return;
        }
        // Piano Roll: high pitch at top -> low pitch at bottom
        for (int pt = 108; pt >= 21; --pt) {
            if (shownData_.fold_scale && shownData_.scale_enabled) {
                if (!core::isPitchInMidiClipScale(pt, shownData_.scale_root,
                                                  shownData_.scale_mode)) {
                    bool occupied = false;
                    for (const auto& n : shownData_.notes) {
                        if (n.pitch == pt) {
                            occupied = true;
                            break;
                        }
                    }
                    if (!occupied) continue;
                }
            }
            rows_.push_back(pt);
        }
        if (rows_.empty()) rows_.push_back(60);
    }

    void computeGhostMask() {
        ghostMask_.assign(shownData_.notes.size(), false);
        if (!previewActive_) return;
        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            const auto& n = shownData_.notes[i];
            bool existed = false;
            for (const auto& orig : baseData_.notes) {
                if (orig.pitch == n.pitch && std::fabs(orig.start - n.start) < 1e-3 &&
                    std::fabs(orig.length - n.length) < 1e-3 &&
                    std::fabs(orig.velocity - n.velocity) < 0.02f) {
                    existed = true;
                    break;
                }
            }
            ghostMask_[i] = !existed;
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
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (rows_[static_cast<size_t>(i)] == pitch) return i;
        }
        return -1;
    }

    double beatAtX(int x) const {
        const int keyW = (shownData_.view_mode == 1) ? 104 : 46;
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));
        return std::clamp(((x - keyW) / static_cast<double>(gridW)) * loopBeats, 0.0, loopBeats);
    }

    int pitchAtY(int y) const {
        const int rIdx = topRowIdx_ + (y - kRulerH) / std::max(1, rowH_);
        if (rIdx < 0 || rIdx >= static_cast<int>(rows_.size())) return -1;
        return rows_[static_cast<size_t>(rIdx)];
    }

    int noteAtPoint(const QPoint& pos, bool& outRightEdge) const {
        outRightEdge = false;
        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = isDrum ? 104 : 46;
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));

        for (int i = static_cast<int>(shownData_.notes.size()) - 1; i >= 0; --i) {
            const auto& n = shownData_.notes[static_cast<size_t>(i)];
            const int rIdx = rowIndexOfPitch(n.pitch);
            if (rIdx < 0) continue;
            const int ny = kRulerH + (rIdx - topRowIdx_) * rowH_;
            if (pos.y() < ny || pos.y() >= ny + rowH_) continue;
            const int x0 = keyW + static_cast<int>(std::lround((n.start / loopBeats) * gridW));
            const int x1 =
                keyW + static_cast<int>(std::lround(((n.start + n.length) / loopBeats) * gridW));
            const int nw = std::max(isDrum ? 8 : 6, x1 - x0);
            if (pos.x() >= x0 && pos.x() <= x0 + nw) {
                outRightEdge = (nw >= 10 && pos.x() >= x0 + nw - 6);
                return i;
            }
        }
        return -1;
    }

    void applyVelocityAtPoint(const QPoint& pos) {
        const int velTop = std::max(kRulerH + 40, height() - kVelLaneH);
        const int velAreaH = std::max(10, height() - velTop - 6);
        const float targetVel = std::clamp(
            1.0f - static_cast<float>(pos.y() - (velTop + 3)) / static_cast<float>(velAreaH),
            0.05f, 1.0f);

        const double clickBeat = beatAtX(pos.x());
        const double tol = std::max(0.14, shownData_.length_beats / 48.0);
        bool touched = false;
        for (size_t i = 0; i < workingData_.notes.size(); ++i) {
            if (!selection_.empty() && !selection_.count(i)) continue;
            if (std::fabs(workingData_.notes[i].start - clickBeat) <= tol) {
                workingData_.notes[i].velocity = targetVel;
                touched = true;
            }
        }
        if (touched) {
            shownData_ = workingData_;
            if (onNotesEdited) onNotesEdited(workingData_, false);
            update();
        }
    }

    void updateMarqueeSelection() {
        selection_.clear();
        const QRect box = QRect(dragStartPos_, dragCurPos_).normalized();
        const bool isDrum = (shownData_.view_mode == 1);
        const int keyW = isDrum ? 104 : 46;
        const int gridW = std::max(40, width() - keyW);
        const double loopBeats = std::max(1.0, static_cast<double>(shownData_.length_beats));

        for (size_t i = 0; i < shownData_.notes.size(); ++i) {
            const auto& n = shownData_.notes[i];
            const int rIdx = rowIndexOfPitch(n.pitch);
            if (rIdx < 0) continue;
            const int ny = kRulerH + (rIdx - topRowIdx_) * rowH_;
            const int x0 = keyW + static_cast<int>(std::lround((n.start / loopBeats) * gridW));
            const int x1 =
                keyW + static_cast<int>(std::lround(((n.start + n.length) / loopBeats) * gridW));
            const QRect nRect(x0, ny, std::max(5, x1 - x0), rowH_);
            if (box.intersects(nRect)) selection_.insert(i);
        }
        if (onSelectionChanged) onSelectionChanged();
    }

    bool hasClip_ = false;
    core::MidiClipData baseData_;
    core::MidiClipData shownData_;
    core::MidiClipData workingData_;
    std::vector<core::MidiClipNote> origDragNotes_;
    std::vector<core::DrumPadVoice> drumVoices_;
    std::vector<int> rows_;
    std::vector<bool> ghostMask_;
    std::unordered_set<size_t> selection_;

    int rowH_ = 14;
    int topRowIdx_ = 34; // around C4
    double playheadBeat_ = 0.0;
    bool playheadActive_ = false;
    bool previewActive_ = false;

    DragMode dragMode_ = DragMode::None;
    int dragNoteIdx_ = -1;
    double dragAnchorBeat_ = 0.0;
    int dragAnchorPitch_ = 60;
    QPoint dragStartPos_;
    QPoint dragCurPos_;
    int auditionPitch_ = -1;
};

// ============================================================================
// MidiClipPanel Implementation
// ============================================================================

MidiClipPanel::MidiClipPanel(QWidget* parent) : QWidget(parent) {
    setStyleSheet(QStringLiteral(
        "QWidget{font-size:11px;color:#D8DEE6;}"
        "QComboBox{background:#1A1D22;border:1px solid #2F353F;border-radius:3px;padding:2px 6px;}"
        "QPushButton{background:#1E2228;border:1px solid #323843;border-radius:3px;padding:3px 8px;}"
        "QPushButton:hover{background:#272C34;}"
        "QPushButton:checked{background:#1E3C35;border:1px solid #80FFD2;color:#80FFD2;font-weight:600;}"
        "QPushButton#primaryApply{background:#80FFD2;color:#0A0D10;border:none;font-weight:700;}"
        "QPushButton#primaryApply:disabled{background:#232830;color:#626A75;}"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 6);
    root->setSpacing(5);

    // --- 1. Top Track & Clip Header Bar ---
    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(5);

    trackBadge_ = new QLabel(QStringLiteral("Layer 1"), this);
    trackBadge_->setStyleSheet(QStringLiteral(
        "background:#182422;color:#80FFD2;border:1px solid #2A4740;border-radius:3px;"
        "padding:2px 7px;font-weight:700;"));
    topBar->addWidget(trackBadge_);

    instCombo_ = new QComboBox(this);
    instCombo_->setMinimumWidth(148);
    instCombo_->setToolTip(QStringLiteral(
        "Layer / Track Instrument (shared across all MIDI Clips on this Layer)"));
    rebuildInstrumentCombo();
    topBar->addWidget(instCombo_);

    vstBrowseBtn_ = new QPushButton(QStringLiteral("VST…"), this);
    vstBrowseBtn_->setToolTip(QStringLiteral("Load a .vst3 or .dll VST Instrument onto this Layer"));
    topBar->addWidget(vstBrowseBtn_);

    vstGuiBtn_ = new QPushButton(QStringLiteral("GUI"), this);
    vstGuiBtn_->setToolTip(QStringLiteral("Open native VST Instrument editor window"));
    vstGuiBtn_->setVisible(false);
    topBar->addWidget(vstGuiBtn_);

    createClipBtn_ = new QPushButton(QStringLiteral("+ MIDI Clip"), this);
    createClipBtn_->setStyleSheet(
        QStringLiteral("background:#1D3831;color:#80FFD2;border:1px solid #3C7A6A;font-weight:600;"));
    createClipBtn_->setToolTip(QStringLiteral("Create a new DAW MIDI Clip in the selected slot"));
    topBar->addWidget(createClipBtn_);

    visualMenuBtn_ = new QPushButton(QStringLiteral("+ Visual ▾"), this);
    visualMenuBtn_->setStyleSheet(
        QStringLiteral("background:#222834;color:#FFB454;border:1px solid #5E4B2E;font-weight:600;"));
    visualMenuBtn_->setToolTip(QStringLiteral(
        "Attach, change, or remove a MIDI-reactive Visual Generator or Video/Image on this MIDI Clip"));
    visualMenuBtn_->setVisible(false);
    topBar->addWidget(visualMenuBtn_);

    routeNodeBtn_ = new QPushButton(QStringLiteral("+ Connect MIDI In"), this);
    routeNodeBtn_->setStyleSheet(
        QStringLiteral("background:#2C2240;color:#D2B8FF;border:1px solid #6E54A3;font-weight:600;"));
    routeNodeBtn_->setToolTip(
        QStringLiteral("Insert and connect a MIDI In module inside this clip's Node Graph"));
    routeNodeBtn_->setVisible(false);
    topBar->addWidget(routeNodeBtn_);

    topBar->addSpacing(4);

    pianoModeBtn_ = new QPushButton(QStringLiteral("Piano"), this);
    pianoModeBtn_->setCheckable(true);
    pianoModeBtn_->setChecked(true);
    drumModeBtn_ = new QPushButton(QStringLiteral("Drum"), this);
    drumModeBtn_->setCheckable(true);
    topBar->addWidget(pianoModeBtn_);
    topBar->addWidget(drumModeBtn_);

    lengthCombo_ = new QComboBox(this);
    lengthCombo_->addItem(QStringLiteral("1 Bar"), 4.0);
    lengthCombo_->addItem(QStringLiteral("2 Bars"), 8.0);
    lengthCombo_->addItem(QStringLiteral("4 Bars"), 16.0);
    lengthCombo_->addItem(QStringLiteral("8 Bars"), 32.0);
    lengthCombo_->setToolTip(QStringLiteral("MIDI Clip loop length"));
    topBar->addWidget(lengthCombo_);

    gridCombo_ = new QComboBox(this);
    gridCombo_->addItem(QStringLiteral("1/4"), 1);
    gridCombo_->addItem(QStringLiteral("1/8"), 2);
    gridCombo_->addItem(QStringLiteral("1/8T"), 3);
    gridCombo_->addItem(QStringLiteral("1/16"), 4);
    gridCombo_->addItem(QStringLiteral("1/16T"), 6);
    gridCombo_->addItem(QStringLiteral("1/32"), 8);
    gridCombo_->setCurrentIndex(3);
    gridCombo_->setToolTip(QStringLiteral("Snap grid subdivision"));
    topBar->addWidget(gridCombo_);

    keyCombo_ = new QComboBox(this);
    for (int k = 0; k < 12; ++k)
        keyCombo_->addItem(QLatin1String(core::midiClipKeyName(k)), k);
    topBar->addWidget(keyCombo_);

    scaleCombo_ = new QComboBox(this);
    scaleCombo_->addItem(QStringLiteral("Chromatic"), -1);
    for (int s = 0; s < core::midiClipScaleCount(); ++s)
        scaleCombo_->addItem(QLatin1String(core::midiClipScaleName(s)), s);
    scaleCombo_->setCurrentIndex(2); // Natural Minor
    topBar->addWidget(scaleCombo_);

    foldCheck_ = new QCheckBox(QStringLiteral("Fold"), this);
    topBar->addWidget(foldCheck_);

    muteMediaCheck_ = new QCheckBox(QStringLiteral("Mute Video Audio"), this);
    muteMediaCheck_->setToolTip(QStringLiteral(
        "Mute original video/audio track so only the Layer Instrument plays"));
    muteMediaCheck_->setVisible(false);
    topBar->addWidget(muteMediaCheck_);

    topBar->addStretch(1);

    clearBtn_ = new QPushButton(QStringLiteral("Clear"), this);
    topBar->addWidget(clearBtn_);

    toolsToggleBtn_ = new QPushButton(QStringLiteral("Random / Tools ▾"), this);
    toolsToggleBtn_->setCheckable(true);
    toolsToggleBtn_->setChecked(true);
    topBar->addWidget(toolsToggleBtn_);

    root->addLayout(topBar);

    // --- 2. Split Body: Piano/Drum Roll Canvas (Left) + Nota Tools Rail (Right) ---
    auto* body = new QHBoxLayout();
    body->setSpacing(6);

    canvas_ = new MidiRollCanvas(this);
    body->addWidget(canvas_, 1);

    // Right Tools Rail (Nota Clip Editor Tools + Random Part/Drum Generator)
    toolsRail_ = new QFrame(this);
    toolsRail_->setFixedWidth(266);
    toolsRail_->setStyleSheet(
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
        outRow->setStyleSheet(QStringLiteral("border:none;"));
        auto* h = new QHBoxLayout(outRow);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(6);
        outLbl = new QLabel(title, outRow);
        outLbl->setFixedWidth(62);
        outLbl->setStyleSheet(QStringLiteral("color:#8E97A4;font-size:10px;border:none;"));
        outBox = new QComboBox(outRow);
        h->addWidget(outLbl);
        h->addWidget(outBox, 1);
        railLay->addWidget(outRow);
    };

    QWidget* partRowDummy = nullptr;
    makeLabeledCombo(QStringLiteral("Part"), partOrModeLabel_, partOrModeCombo_, partRowDummy);
    makeLabeledCombo(QStringLiteral("Genre A"), partOrModeLabel_, genreACombo_, genreARow_);
    // Fix partOrModeLabel_ pointer separated from genreA label
    partOrModeLabel_ = partRowDummy->findChild<QLabel*>();

    QLabel* genreBLbl = nullptr;
    makeLabeledCombo(QStringLiteral("Mix With"), genreBLbl, genreBCombo_, genreBRow_);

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
        outRow->setStyleSheet(QStringLiteral("border:none;"));
        auto* h = new QHBoxLayout(outRow);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(5);
        outTitle = new QLabel(title, outRow);
        outTitle->setFixedWidth(62);
        outTitle->setStyleSheet(QStringLiteral("color:#8E97A4;font-size:10px;border:none;"));
        outSlider = new QSlider(Qt::Horizontal, outRow);
        outSlider->setRange(minV, maxV);
        outSlider->setValue(initV);
        outVal = new QLabel(QString::number(initV), outRow);
        outVal->setFixedWidth(34);
        outVal->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        outVal->setStyleSheet(QStringLiteral("color:#B8C1CE;font-size:10px;border:none;"));
        h->addWidget(outTitle);
        h->addWidget(outSlider, 1);
        h->addWidget(outVal);
        railLay->addWidget(outRow);
    };

    QLabel* mixTitle = nullptr;
    makeSliderRow(QStringLiteral("Mix A/B"), 0, 100, 50, mixTitle, mixSlider_, mixValLabel_, mixRow_);

    altBarsCheck_ = new QCheckBox(QStringLiteral("Alternate Bars (A / B)"), toolsRail_);
    altBarsCheck_->setStyleSheet(QStringLiteral("border:none;font-size:10px;color:#9BA4B2;"));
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

    // Seed + Reroll + Surprise + Replace/Add + Apply/Revert footer
    auto* seedRow = new QHBoxLayout();
    seedRow->setSpacing(4);
    seedLabel_ = new QLabel(QStringLiteral("SEED #1"), toolsRail_);
    seedLabel_->setStyleSheet(QStringLiteral("color:#8E97A4;font-size:10px;font-weight:700;border:none;"));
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
    statusLabel_->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:10px;border:none;"));
    railLay->addWidget(statusLabel_);

    auto* commitRow = new QHBoxLayout();
    commitRow->setSpacing(5);
    revertBtn_ = new QPushButton(QStringLiteral("Revert"), toolsRail_);
    applyBtn_ = new QPushButton(QStringLiteral("Apply"), toolsRail_);
    applyBtn_->setObjectName(QStringLiteral("primaryApply"));
    applyBtn_->setEnabled(false);
    commitRow->addWidget(revertBtn_, 1);
    commitRow->addWidget(applyBtn_, 2);
    railLay->addLayout(commitRow);

    body->addWidget(toolsRail_);
    root->addLayout(body, 1);

    // --- Signal Connections ---
    connect(toolsToggleBtn_, &QPushButton::toggled, toolsRail_, &QWidget::setVisible);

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
        onLayerInstrumentChanged(ctx_.layerIndex, spec);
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
    connect(gridCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.grid_division = gridCombo_->itemData(idx).toInt();
        commitDirectEdit(next, false);
    });
    connect(keyCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.scale_root = keyCombo_->itemData(idx).toInt();
        commitDirectEdit(next, false);
        if (previewActive_) runToolPreview();
    });
    connect(scaleCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        const int sc = scaleCombo_->itemData(idx).toInt();
        next.scale_enabled = (sc >= 0);
        if (sc >= 0) next.scale_mode = sc;
        commitDirectEdit(next, false);
        if (previewActive_) runToolPreview();
    });
    connect(foldCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncingUi_ || !ctx_.hasClip) return;
        core::MidiClipData next = ctx_.midi;
        next.fold_scale = on;
        commitDirectEdit(next, false);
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
        mixRow_->setEnabled(genreBCombo_->currentIndex() > 0);
        altBarsCheck_->setEnabled(genreBCombo_->currentIndex() > 0);
        runToolPreview();
    };
    connect(partOrModeCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(genreACombo_, QOverload<int>::of(&QComboBox::activated), this,
            [triggerPreviewOnChange](int) { triggerPreviewOnChange(); });
    connect(genreBCombo_, QOverload<int>::of(&QComboBox::activated), this,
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

    const auto vstList = VstHostManager::instance().availablePlugins(false);
    for (const auto& vp : vstList) {
        instCombo_->addItem(
            QStringLiteral("VST: %1").arg(QString::fromStdString(vp.name)),
            QStringLiteral("vst:") + QString::fromStdString(vp.path));
    }
    instCombo_->addItem(QStringLiteral("Browse VST3 / VST2 (.vst3 / .dll)…"),
                        QStringLiteral("browse_vst"));
}

void MidiClipPanel::setContext(const Context& nextCtx) {
    const bool clipChanged = (ctx_.clipId != nextCtx.clipId || ctx_.hasClip != nextCtx.hasClip);
    if (clipChanged && previewActive_) {
        cancelPreview(true);
    }
    ctx_ = nextCtx;
    syncControlsFromData();
    canvas_->setClipState(ctx_.hasClip, ctx_.midi, previewActive_ ? &previewData_ : nullptr,
                          ctx_.drumVoices);
    if (clipChanged && ctx_.hasClip) {
        canvas_->centerOnNotes();
    }
}

void MidiClipPanel::setPlayheadBeat(double beat, bool playing) {
    canvas_->setPlayhead(beat, playing);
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

void MidiClipPanel::syncControlsFromData() {
    syncingUi_ = true;

    const QString layerTitle =
        ctx_.layerIndex >= 0
            ? (ctx_.layerName.empty()
                   ? QStringLiteral("Layer %1").arg(ctx_.layerIndex + 1)
                   : QString::fromStdString(ctx_.layerName))
            : QStringLiteral("No Layer");
    trackBadge_->setText(layerTitle);

    // Sync Layer Instrument Combo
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
    vstGuiBtn_->setVisible(ctx_.layerInstrument.kind == "vst" &&
                           !ctx_.layerInstrument.plugin_path.empty());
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
    routeNodeBtn_->setVisible(ctx_.hasClip && ctx_.isNodeGraphClip && !ctx_.nodeGraphHasMidiIn);
    muteMediaCheck_->setVisible(ctx_.hasClip && !ctx_.isPureMidiClip && !ctx_.isNodeGraphClip);

    const bool en = ctx_.hasClip;
    pianoModeBtn_->setEnabled(en);
    drumModeBtn_->setEnabled(en);
    lengthCombo_->setEnabled(en);
    gridCombo_->setEnabled(en);
    keyCombo_->setEnabled(en);
    scaleCombo_->setEnabled(en);
    foldCheck_->setEnabled(en);
    clearBtn_->setEnabled(en);

    if (en) {
        pianoModeBtn_->setChecked(ctx_.midi.view_mode == 0);
        drumModeBtn_->setChecked(ctx_.midi.view_mode == 1);

        int lenIdx = 0;
        if (ctx_.midi.length_beats >= 24.0f) lenIdx = 3;
        else if (ctx_.midi.length_beats >= 12.0f) lenIdx = 2;
        else if (ctx_.midi.length_beats >= 6.0f) lenIdx = 1;
        lengthCombo_->setCurrentIndex(lenIdx);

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
        if (!previewActive_) {
            statusLabel_->setText(QStringLiteral("Clip: %1 notes").arg(ctx_.midi.notes.size()));
        }
    } else {
        statusLabel_->setText(QStringLiteral("Select or create a MIDI Clip"));
    }

    syncingUi_ = false;
}

void MidiClipPanel::commitDirectEdit(const core::MidiClipData& edited, bool pushUndo) {
    ctx_.midi = edited;
    canvas_->setClipState(ctx_.hasClip, ctx_.midi, nullptr, ctx_.drumVoices);
    syncControlsFromData();
    if (ctx_.clipId != 0 && onCommitMidiClip) {
        onCommitMidiClip(ctx_.clipId, ctx_.midi, pushUndo);
    }
}

void MidiClipPanel::rebuildToolParamsUi() {
    syncingUi_ = true;
    toolPickerCombo_->clear();
    partOrModeCombo_->clear();
    rateOrOctCombo_->clear();

    if (!toolKindTransform_) {
        toolPickerCombo_->addItem(QStringLiteral("Random Part (Bass / Pad / Melody)"));
        toolPickerCombo_->addItem(QStringLiteral("Random Drum Groove (21 Genres)"));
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
        altBarsCheck_->setVisible(isDrum);
        mixRow_->setEnabled(genreBCombo_->currentIndex() > 0);
        altBarsCheck_->setEnabled(genreBCombo_->currentIndex() > 0);

        if (isPart) {
            partOrModeLabel_->setText(QStringLiteral("Part"));
            partOrModeCombo_->addItems(
                {QStringLiteral("Bassline"), QStringLiteral("Pad (Voice-Led)"), QStringLiteral("Melody (Motif)")});
            partOrModeCombo_->parentWidget()->setVisible(true);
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
        } else if (selectedGenTool_ == 2) { // Seed
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Pitch Var"));
            variationTitleLabel_->setText(QStringLiteral("Rhythm Var"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsTitleLabel_->setText(QStringLiteral("Range (st)"));
            stepsSlider_->setRange(4, 24);
            stepsSlider_->setValue(12);
            stepsRow_->setVisible(true);
        } else if (selectedGenTool_ == 3) { // Euclidean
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
        } else { // Stacks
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
        altBarsCheck_->setVisible(false);

        rateOrOctLabel_->setText(QStringLiteral("Rate"));
        rateOrOctCombo_->addItems({QStringLiteral("1/8"), QStringLiteral("1/16"), QStringLiteral("1/32")});
        rateOrOctCombo_->setCurrentIndex(1);
        rateOrOctCombo_->parentWidget()->setVisible(true);

        if (selectedTxTool_ == 0) { // Recombine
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
        } else if (selectedTxTool_ == 1) { // Ornament
            partOrModeLabel_->setText(QStringLiteral("Type"));
            partOrModeCombo_->addItems({QStringLiteral("Grace Note"), QStringLiteral("Trill"),
                                        QStringLiteral("Mordent"), QStringLiteral("Turn"),
                                        QStringLiteral("Flam"), QStringLiteral("Roll / Ratchet")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Chance"));
            variationTitleLabel_->setText(QStringLiteral("Gate"));
            stepsRow_->setVisible(false);
        } else if (selectedTxTool_ == 2) { // Arpeggiate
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
        } else if (selectedTxTool_ == 3) { // Connect
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Fill %"));
            variationTitleLabel_->setText(QStringLiteral("Gate"));
            stepsTitleLabel_->setText(QStringLiteral("Max Steps"));
            stepsSlider_->setRange(1, 12);
            stepsSlider_->setValue(4);
            stepsRow_->setVisible(true);
        } else if (selectedTxTool_ == 4) { // Strum
            partOrModeLabel_->setText(QStringLiteral("Direction"));
            partOrModeCombo_->addItems({QStringLiteral("Up"), QStringLiteral("Down"),
                                        QStringLiteral("Alternate"), QStringLiteral("Center-Out"),
                                        QStringLiteral("Random")});
            partOrModeCombo_->parentWidget()->setVisible(true);
            densityTitleLabel_->setText(QStringLiteral("Spread"));
            variationTitleLabel_->setText(QStringLiteral("Tension"));
            rateOrOctCombo_->parentWidget()->setVisible(false);
            stepsRow_->setVisible(false);
        } else if (selectedTxTool_ == 5) { // Quantize
            partOrModeCombo_->parentWidget()->setVisible(false);
            densityTitleLabel_->setText(QStringLiteral("Strength"));
            variationTitleLabel_->setText(QStringLiteral("Swing"));
            stepsTitleLabel_->setText(QStringLiteral("Humanize"));
            stepsSlider_->setRange(0, 100);
            stepsSlider_->setValue(10);
            stepsRow_->setVisible(true);
        } else { // Velocity Shaper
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
    // Auto-create a MIDI Clip if user rolls a generator on an empty selected slot!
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
    }
    densitySlider_->setValue(38 + static_cast<int>(u01(sRng) * 42.0));
    variationSlider_->setValue(18 + static_cast<int>(u01(sRng) * 45.0));
    toolSeed_ = (sRng() % 9998u) + 1u;
    seedLabel_->setText(QStringLiteral("SEED #%1").arg(toolSeed_));
    syncingUi_ = false;
    runToolPreview();
}

QPixmap MidiClipPanel::renderPoster(const core::MidiClipData& data, int width, int height) {
    QImage img(width, height, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor("#101318"));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    const double loop = std::max(1.0, static_cast<double>(data.length_beats));
    const int padX = 8, padY = 16;
    const int areaW = std::max(10, width - padX * 2);
    const int areaH = std::max(10, height - padY - 10);

    // Subtle bar lines
    const int bars = std::clamp(static_cast<int>(std::round(loop / 4.0)), 1, 16);
    p.setPen(QColor("#1E242E"));
    for (int b = 0; b <= bars; ++b) {
        const int x = padX + (areaW * b) / bars;
        p.drawLine(x, padY, x, padY + areaH);
    }

    QFont f = p.font();
    f.setPixelSize(9);
    f.setBold(true);
    p.setFont(f);
    p.setPen(data.view_mode == 1 ? QColor("#FF9F0A") : QColor("#80FFD2"));
    p.drawText(QRect(padX, 2, areaW, 13), Qt::AlignLeft | Qt::AlignVCenter,
               data.view_mode == 1
                   ? QStringLiteral("MIDI DRUM · %1B").arg(bars)
                   : QStringLiteral("MIDI · %1 %2")
                         .arg(QLatin1String(core::midiClipKeyName(data.scale_root)))
                         .arg(QLatin1String(core::midiClipScaleName(data.scale_mode))));

    if (data.notes.empty()) {
        p.setPen(QColor("#596270"));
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
        QColor c = (data.view_mode == 1) ? QColor("#FF9F0A") : QColor("#80FFD2");
        c.setAlphaF(0.45f + 0.55f * n.velocity);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(x0, y0, nw, noteH), 1.2, 1.2);
    }

    return QPixmap::fromImage(img);
}

} // namespace rona::ui
