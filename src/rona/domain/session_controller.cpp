#include "rona/domain/session_controller.h"

#include <algorithm>
#include <cmath>

#include "rona/domain/playback.h"

namespace rona::core {
namespace {

double snapBoundary(double beat, int snap, double beatsPerBar) {
    const double bar = beatsPerBar > 0.0 ? beatsPerBar : 4.0;
    switch (snap) {
        case 1: return std::floor(beat) + 1.0;
        case 2: return (std::floor(beat / bar) + 1.0) * bar;
        case 3: return (std::floor(beat / (bar * 2.0)) + 1.0) * bar * 2.0;
        case 4: return (std::floor(beat / (bar * 4.0)) + 1.0) * bar * 4.0;
        case 5: return (std::floor(beat / (bar * 0.5)) + 1.0) * bar * 0.5;
        case 6: return (std::floor(beat / (bar * 0.25)) + 1.0) * bar * 0.25;
        case 7: return (std::floor(beat / (bar * 8.0)) + 1.0) * bar * 8.0;
        default: return beat;
    }
}

} // namespace

SessionController::SessionController(int layerCount) {
    setLayerCount(std::max(0, layerCount));
}

void SessionController::setLayerCount(int layerCount) {
    layerCount = std::max(0, layerCount);
    layers_.resize(static_cast<size_t>(layerCount));
    states_.resize(static_cast<size_t>(layerCount));
    autopilotBags_.resize(static_cast<size_t>(layerCount));
}

double SessionController::random01() {
    std::uniform_real_distribution<double> dist(0.0, 0.999999);
    return dist(rng_);
}

void SessionController::configureLayer(int layer, SessionLayerConfig config) {
    if (layer < 0) return;
    if (layer >= layerCount()) setLayerCount(layer + 1);
    layers_[static_cast<size_t>(layer)] = std::move(config);
}

void SessionController::setCell(int layer, int column, const SessionCellInfo& cell) {
    if (layer < 0 || column < 0) return;
    if (layer >= layerCount()) setLayerCount(layer + 1);
    auto& cells = layers_[static_cast<size_t>(layer)].cells;
    if (static_cast<int>(cells.size()) <= column) cells.resize(static_cast<size_t>(column) + 1, {});
    cells[static_cast<size_t>(column)] = cell;
}

void SessionController::setLaunchQuantise(LaunchQuantise quantise, double beatsPerBar) {
    quantise_ = quantise;
    beatsPerBar_ = beatsPerBar > 0.0 && std::isfinite(beatsPerBar) ? beatsPerBar : 4.0;
}

const SessionLayerState& SessionController::layerState(int layer) const {
    static const SessionLayerState empty;
    if (layer < 0 || layer >= layerCount()) return empty;
    return states_[static_cast<size_t>(layer)];
}

void SessionController::setLayerState(int layer, const SessionLayerState& state) {
    if (layer < 0 || layer >= layerCount()) return;
    states_[static_cast<size_t>(layer)] = state;
}

SessionCellInfo SessionController::cellAt(int layer, int column) const {
    if (layer < 0 || layer >= layerCount() || column < 0) return {};
    const auto& cells = layers_[static_cast<size_t>(layer)].cells;
    if (column >= static_cast<int>(cells.size())) return {};
    return cells[static_cast<size_t>(column)];
}

bool SessionController::hasCell(int layer, int column) const {
    return cellAt(layer, column).hasClip;
}

void SessionController::cancelAllQueues() {
    for (SessionLayerState& state : states_) {
        state.queuedColumn.reset();
        state.queuedClear = false;
        state.queuedTrigger = false;
    }
    queuedColumn_ = -1;
}

void SessionController::updateQueuedColumnIndicator() {
    bool any = false;
    for (const SessionLayerState& state : states_) {
        if (state.queuedColumn || state.queuedClear) {
            any = true;
            break;
        }
    }
    if (!any) queuedColumn_ = -1;
}

void SessionController::activateLayer(int layer, int column, uint64_t clipId, double beat,
                                      const std::string& detail, bool fromColumn) {
    if (layer < 0 || layer >= layerCount()) return;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    state.activeColumn = column;
    state.activeClipId = clipId;
    state.generation++;
    state.queuedColumn.reset();
    state.queuedClear = false;
    state.queuedTrigger = false;
    state.error = false;
    state.activeSinceSeconds = nowSeconds_;
    state.activeSinceBeat = beat;
    SessionEvent ev;
    ev.type = SessionEventType::Launched;
    ev.layer = layer;
    ev.column = column;
    ev.clipId = clipId;
    ev.beat = beat;
    ev.detail = detail;
    ev.fromColumn = fromColumn;
    events_.push_back(std::move(ev));
}

void SessionController::stopLayerInternal(int layer, double beat, SessionEventType type) {
    if (layer < 0 || layer >= layerCount()) return;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    const bool hadActive = state.activeColumn.has_value() || state.activeClipId != 0;
    const bool hadQueue = state.queuedColumn.has_value() || state.queuedClear;
    state.activeColumn.reset();
    state.activeClipId = 0;
    state.generation++;
    state.queuedColumn.reset();
    state.queuedClear = false;
    state.queuedTrigger = false;
    state.error = false;
    state.activeSinceSeconds = 0.0;
    state.activeSinceBeat = 0.0;
    if (layer < static_cast<int>(autopilotBags_.size())) autopilotBags_[layer].clear();
    if (hadActive || hadQueue) {
        SessionEvent ev;
        ev.type = type;
        ev.layer = layer;
        ev.beat = beat;
        events_.push_back(std::move(ev));
    }
    updateQueuedColumnIndicator();
}

void SessionController::applyColumnImmediate(int column, double beat,
                                             const std::function<bool(int)>& allowLayer) {
    for (int l = 0; l < layerCount(); ++l) {
        SessionLayerState& state = states_[static_cast<size_t>(l)];
        const SessionLayerConfig& layer = layers_[static_cast<size_t>(l)];
        state.queuedColumn.reset();
        state.queuedClear = false;
        state.queuedTrigger = false;
        if (allowLayer && !allowLayer(l)) continue;
        if (layer.ignoreColumn == 1) continue;
        const SessionCellInfo cell = cellAt(l, column);
        if (cell.hasClip) {
            if (!columnTriggerApplies(layer.ignoreColumn, cell.ignoreColumn)) continue;
            activateLayer(l, column, cell.clipId, beat, {}, true);
        } else {
            if (state.activeColumn || state.activeClipId != 0) {
                state.activeColumn.reset();
                state.activeClipId = 0;
                state.generation++;
                state.error = false;
                SessionEvent ev;
                ev.type = SessionEventType::Stopped;
                ev.layer = l;
                ev.beat = beat;
                ev.fromColumn = true;
                events_.push_back(std::move(ev));
            }
        }
    }
    activeColumn_ = column;
    queuedColumn_ = -1;
}

void SessionController::applyTriggerNow(int layer, int column, double beat) {
    const SessionCellInfo cell = cellAt(layer, column);
    if (!cell.hasClip) {
        stopLayerInternal(layer, beat, SessionEventType::Stopped);
        return;
    }
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    if (cell.trigger == TriggerStyle::Toggle && state.activeColumn == column &&
        state.activeClipId == cell.clipId) {
        stopLayerInternal(layer, beat, SessionEventType::Stopped);
        return;
    }
    state.queuedColumn.reset();
    state.queuedClear = false;
    activateLayer(layer, column, cell.clipId, beat);
}

void SessionController::launchColumn(int column, double nowBeat,
                                     const std::function<bool(int)>& allowLayer) {
    if (column < 0 || layerCount() == 0) return;
    if (quantise_ == LaunchQuantise::Off) {
        applyColumnImmediate(column, nowBeat, allowLayer);
        return;
    }
    const double boundary = next_launch_beat(nowBeat, quantise_, beatsPerBar_);
    for (int l = 0; l < layerCount(); ++l) {
        SessionLayerConfig& layer = layers_[static_cast<size_t>(l)];
        SessionLayerState& state = states_[static_cast<size_t>(l)];
        // A new column launch supersedes any previous queued command on every layer,
        // including layers excluded by lock/focus or per-cell ignore-column rules.
        state.queuedColumn.reset();
        state.queuedClear = false;
        state.queuedTrigger = false;
        state.queuedBeat = 0.0;
        if (allowLayer && !allowLayer(l)) continue;
        if (layer.ignoreColumn == 1) continue;
        const SessionCellInfo cell = cellAt(l, column);
        if (cell.hasClip) {
            if (!columnTriggerApplies(layer.ignoreColumn, cell.ignoreColumn)) continue;
            state.queuedColumn = column;
            state.queuedClear = false;
            state.queuedTrigger = false;
            state.queuedBeat = boundary;
        } else {
            state.queuedColumn.reset();
            state.queuedClear = true;
            state.queuedTrigger = false;
            state.queuedBeat = boundary;
        }
        SessionEvent ev;
        ev.type = SessionEventType::Queued;
        ev.layer = l;
        ev.column = cell.hasClip ? column : -1;
        ev.clipId = cell.hasClip ? cell.clipId : 0;
        ev.beat = boundary;
        ev.fromColumn = true;
        events_.push_back(std::move(ev));
    }
    queuedColumn_ = column;
}

void SessionController::triggerCell(int layer, int column, double nowBeat) {
    if (layer < 0 || layer >= layerCount() || column < 0) return;
    cancelAllQueues();
    activeColumn_ = -1;
    const SessionCellInfo cell = cellAt(layer, column);
    if (!cell.hasClip) {
        stopLayerInternal(layer, nowBeat, SessionEventType::Stopped);
        return;
    }
    if (cell.beatSnap < 0 ||
        (quantise_ == LaunchQuantise::Off && cell.beatSnap == 0)) {
        applyTriggerNow(layer, column, nowBeat);
        return;
    }
    const double boundary = cell.beatSnap > 0
                                ? snapBoundary(nowBeat, cell.beatSnap, beatsPerBar_)
                                : next_launch_beat(nowBeat, quantise_, beatsPerBar_);
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    state.queuedColumn = column;
    state.queuedClear = false;
    state.queuedTrigger = true;
    state.queuedBeat = boundary;
    SessionEvent ev;
    ev.type = SessionEventType::Queued;
    ev.layer = layer;
    ev.column = column;
    ev.clipId = cell.clipId;
    ev.beat = boundary;
    events_.push_back(std::move(ev));
}

void SessionController::scheduleAt(double atBeat, SessionCommandKind kind, int layer,
                                   int column) {
    if (!std::isfinite(atBeat)) return;
    ScheduledSessionCommand cmd;
    cmd.atBeat = std::max(0.0, atBeat);
    cmd.sequence = nextSequence_++;
    cmd.kind = kind;
    cmd.layer = layer;
    cmd.column = column;
    scheduled_.push_back(cmd);
}

void SessionController::stopAll(double nowBeat) {
    cancelAllQueues();
    for (int l = 0; l < layerCount(); ++l)
        stopLayerInternal(l, nowBeat, SessionEventType::Stopped);
    activeColumn_ = -1;
    queuedColumn_ = -1;
}

void SessionController::clearLayer(int layer) {
    if (layer < 0 || layer >= layerCount()) return;
    stopLayerInternal(layer, 0.0, SessionEventType::ClearedLayer);
}

void SessionController::stopLayer(int layer) {
    stopLayerInternal(layer, 0.0, SessionEventType::Stopped);
}

void SessionController::notifyEnded(int layer, uint64_t clipId, double nowBeat,
                                    double nowSeconds) {
    if (layer < 0 || layer >= layerCount()) return;
    if (nowSeconds >= 0.0) nowSeconds_ = nowSeconds;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    if (!state.activeColumn || state.activeClipId != clipId) return;
    const SessionCellInfo cell = cellAt(layer, *state.activeColumn);
    const int column = *state.activeColumn;
    SessionEvent ev;
    ev.type = SessionEventType::Ended;
    ev.layer = layer;
    ev.column = column;
    ev.clipId = clipId;
    ev.beat = nowBeat;
    events_.push_back(std::move(ev));
    if (cell.playMode == PlayMode::OnceClear) {
        state.activeColumn.reset();
        state.activeClipId = 0;
        state.generation++;
        state.activeSinceSeconds = 0.0;
        state.activeSinceBeat = 0.0;
        return;
    }
    // G4.3: autopilot walk moved from the host UI into the controller. Off (default)
    // leaves the active clip untouched.
    if (cell.autopilot != Autopilot::Off && !transportPaused_)
        advanceAutopilot(layer, nowBeat, nowSeconds);
}

void SessionController::advanceAutopilot(int layer, double nowBeat, double nowSeconds) {
    if (layer < 0 || layer >= layerCount()) return;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    if (!state.activeColumn || !state.autopilotAllowed) return;
    const SessionCellInfo currentCell = cellAt(layer, *state.activeColumn);
    const Autopilot mode = currentCell.autopilot;
    if (mode == Autopilot::Off) return;
    const auto& cells = layers_[static_cast<size_t>(layer)].cells;
    std::vector<size_t> occupied;
    std::vector<bool> has;
    has.reserve(cells.size());
    for (size_t i = 0; i < cells.size(); ++i) {
        has.push_back(cells[i].hasClip);
        if (cells[i].hasClip) occupied.push_back(i);
    }
    if (occupied.empty()) return;
    const size_t active = static_cast<size_t>(*state.activeColumn);
    std::optional<size_t> target;
    if (mode == Autopilot::Random) {
        if (currentCell.autopilotRandom == AutopilotRandom::Other) {
            std::vector<size_t> candidates;
            for (size_t i : occupied)
                if (i != active) candidates.push_back(i);
            if (candidates.empty()) candidates = occupied;
            target = candidates[static_cast<size_t>(random01() * candidates.size()) %
                                candidates.size()];
        } else if (currentCell.autopilotRandom == AutopilotRandom::Bag) {
            std::vector<int>& bag = autopilotBags_[static_cast<size_t>(layer)];
            bag.erase(std::remove(bag.begin(), bag.end(), static_cast<int>(active)), bag.end());
            if (bag.empty()) {
                bag.clear();
                for (size_t i : occupied) {
                    if (i != active || occupied.size() == 1) bag.push_back(static_cast<int>(i));
                }
            }
            if (!bag.empty()) {
                const size_t pick =
                    static_cast<size_t>(random01() * static_cast<double>(bag.size())) %
                    bag.size();
                target = static_cast<size_t>(bag[pick]);
                bag.erase(bag.begin() + static_cast<std::ptrdiff_t>(pick));
            }
        } else {
            target = occupied[static_cast<size_t>(random01() * occupied.size()) %
                              occupied.size()];
        }
    } else if (!currentCell.autopilotLoop &&
               (mode == Autopilot::Next || mode == Autopilot::Previous)) {
        if (mode == Autopilot::Next) {
            for (size_t i : occupied)
                if (i > active) {
                    target = i;
                    break;
                }
        } else {
            for (size_t i : occupied)
                if (i < active) target = i;
        }
    } else {
        target = autopilot_column(has, active, mode, random01());
    }
    if (target && (*target >= cells.size() || !cells[*target].hasClip)) target.reset();
    if (!target) {
        state.activeSinceSeconds = nowSeconds_;
        state.activeSinceBeat = nowBeat;
        return;
    }
    const int column = static_cast<int>(*target);
    const SessionCellInfo next = cellAt(layer, column);
    activateLayer(layer, column, next.clipId, nowBeat, "autopilot");
}

bool SessionController::applyTransportEvent(SessionBoundaryKind kind, int layer, int target,
                                            double atBeat, double nowSeconds) {
    if (nowSeconds >= 0.0) nowSeconds_ = nowSeconds;
    if (kind == SessionBoundaryKind::LaunchColumn) {
        if (layerCount() == 0 || target < 0) return false;
        int maxColumns = 0;
        for (const SessionLayerConfig& layer : layers_)
            maxColumns = std::max(maxColumns, static_cast<int>(layer.cells.size()));
        if (maxColumns == 0 || target >= maxColumns) return false;
        applyColumnImmediate(target, atBeat);
        return true;
    }
    if (kind == SessionBoundaryKind::Stop && layer < 0) {
        stopAll(atBeat);
        return true;
    }
    if (layer < 0 || layer >= layerCount()) return false;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    if (kind == SessionBoundaryKind::Launch) {
        if (!state.queuedColumn || *state.queuedColumn != target) return false;
        const int column = target;
        const SessionCellInfo cell = cellAt(layer, column);
        if (cell.hasClip) {
            if (state.queuedTrigger) {
                applyTriggerNow(layer, column, atBeat);
            } else {
                activateLayer(layer, column, cell.clipId, atBeat, {}, true);
            }
        } else {
            stopLayerInternal(layer, atBeat, SessionEventType::Stopped);
        }
        state.queuedColumn.reset();
        state.queuedClear = false;
        state.queuedTrigger = false;
        updateQueuedColumnIndicator();
        return true;
    }
    if (kind == SessionBoundaryKind::Clear || kind == SessionBoundaryKind::Stop) {
        if (!state.queuedColumn && !state.queuedClear) return false;
        if (kind == SessionBoundaryKind::Clear && !state.queuedClear) return false;
        stopLayerInternal(layer, atBeat, SessionEventType::Stopped);
        updateQueuedColumnIndicator();
        return true;
    }
    return false;
}

void SessionController::notifyError(int layer, uint64_t clipId, const std::string& message,
                                    double nowBeat) {
    if (layer < 0 || layer >= layerCount()) return;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    if (state.activeClipId != clipId && clipId != 0) return;
    state.error = true;
    SessionEvent ev;
    ev.type = SessionEventType::Error;
    ev.layer = layer;
    ev.column = state.activeColumn.value_or(-1);
    ev.clipId = clipId;
    ev.beat = nowBeat;
    ev.detail = message;
    events_.push_back(std::move(ev));
}

void SessionController::overrideLayer(int layer, int column, uint64_t clipId, double nowBeat) {
    if (layer < 0 || layer >= layerCount()) return;
    SessionLayerState& state = states_[static_cast<size_t>(layer)];
    state.queuedColumn.reset();
    state.queuedClear = false;
    activateLayer(layer, column, clipId, nowBeat, "timeline-override");
}

std::vector<SessionEvent> SessionController::advance(double nowBeat, double nowSeconds) {
    if (nowSeconds >= 0.0) nowSeconds_ = nowSeconds;
    if (!transportPaused_) {
        // 1) Explicit scheduled commands (Timeline / future scheduler integration).
        std::sort(scheduled_.begin(), scheduled_.end(),
                  [](const ScheduledSessionCommand& a, const ScheduledSessionCommand& b) {
                      if (a.atBeat != b.atBeat) return a.atBeat < b.atBeat;
                      return a.sequence < b.sequence;
                  });
        size_t consumed = 0;
        constexpr double kEps = 1e-9;
        for (const ScheduledSessionCommand& cmd : scheduled_) {
            if (cmd.atBeat > nowBeat + kEps) break;
            ++consumed;
            switch (cmd.kind) {
                case SessionCommandKind::LaunchColumn:
                    applyColumnImmediate(cmd.column, cmd.atBeat);
                    break;
                case SessionCommandKind::TriggerCell:
                    applyTriggerNow(cmd.layer, cmd.column, cmd.atBeat);
                    break;
                case SessionCommandKind::StopLayer:
                    stopLayerInternal(cmd.layer, cmd.atBeat, SessionEventType::Stopped);
                    break;
                case SessionCommandKind::ClearLayer:
                    stopLayerInternal(cmd.layer, cmd.atBeat, SessionEventType::ClearedLayer);
                    break;
            }
        }
        if (consumed > 0)
            scheduled_.erase(scheduled_.begin(),
                             scheduled_.begin() + static_cast<long>(consumed));

        // 2) Queued Session launches/column clears due at this beat (wall-clock fallback
        // when the audio engine scheduler is not executing boundaries, or unit tests). When
        // external boundary execution is active (G2.4), the audio scheduler fires these via
        // applyTransportEvent instead and this check is skipped.
        if (!externalBoundary_) {
            for (int l = 0; l < layerCount(); ++l) {
                SessionLayerState& state = states_[static_cast<size_t>(l)];
                if (!state.queuedColumn && !state.queuedClear) continue;
                if (state.queuedBeat > nowBeat + kEps) continue;
                if (state.queuedClear) {
                    stopLayerInternal(l, state.queuedBeat, SessionEventType::Stopped);
                } else if (state.queuedColumn) {
                    const int column = *state.queuedColumn;
                    const SessionCellInfo cell = cellAt(l, column);
                    if (cell.hasClip) {
                        if (state.queuedTrigger)
                            applyTriggerNow(l, column, state.queuedBeat);
                        else
                            activateLayer(l, column, cell.clipId, state.queuedBeat, {}, true);
                    } else {
                        stopLayerInternal(l, state.queuedBeat, SessionEventType::Stopped);
                    }
                }
                state.queuedColumn.reset();
                state.queuedClear = false;
                state.queuedTrigger = false;
            }
            updateQueuedColumnIndicator();
        }

        // 3) G4.3: autopilot with Beats/Seconds duration expires inside the controller.
        for (int l = 0; l < layerCount(); ++l) {
            SessionLayerState& state = states_[static_cast<size_t>(l)];
            if (!state.activeColumn || !state.autopilotAllowed) continue;
            const SessionCellInfo cell = cellAt(l, *state.activeColumn);
            if (cell.autopilot == Autopilot::Off) continue;
            if (cell.autopilotDurationType == AutopilotDuration::Beats) {
                if (cell.autopilotDuration > 0.05 &&
                    nowBeat - state.activeSinceBeat >= cell.autopilotDuration)
                    advanceAutopilot(l, nowBeat, nowSeconds);
            } else if (cell.autopilotDurationType == AutopilotDuration::Seconds) {
                if (cell.autopilotDuration > 0.05 &&
                    nowSeconds_ - state.activeSinceSeconds >= cell.autopilotDuration)
                    advanceAutopilot(l, nowBeat, nowSeconds);
            }
        }
    }
    std::vector<SessionEvent> out;
    out.swap(events_);
    return out;
}

} // namespace rona::core
