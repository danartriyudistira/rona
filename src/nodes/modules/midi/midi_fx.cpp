#include "nodes/modules/midi/midi_fx.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

float paramNum(const json& params, const char* key, float fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_number()) return fallback;
    return it->get<float>();
}

bool paramBool(const json& params, const char* key, bool fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<float>() > 0.5f;
    return fallback;
}

std::string paramStr(const json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

} // namespace

// ============================================================================
// 1. ChorderEngine
// ============================================================================

int ChorderEngine::buildChordPitches(uint8_t baseNote,
                                     std::array<uint8_t, 5>& outPitches) const {
    const int root = static_cast<int>(baseNote);
    std::array<int, 5> rawIntervals{};
    int count = 3;

    const bool isMajorLike = (config_.scale == SequencerScale::Major ||
                              config_.scale == SequencerScale::Pelog ||
                              config_.scale == SequencerScale::PelogBem);
    const int third = isMajorLike ? 4 : 3;
    const int seventh = isMajorLike ? 11 : 10;

    switch (config_.chord_type) {
    case ChordType::Triad:
        rawIntervals = {0, third, 7, 0, 0};
        count = 3;
        break;
    case ChordType::Seventh:
        rawIntervals = {0, third, 7, seventh, 0};
        count = 4;
        break;
    case ChordType::Ninth:
        rawIntervals = {0, third, 7, seventh, 14};
        count = 5;
        break;
    case ChordType::Sus4:
        rawIntervals = {0, 5, 7, 0, 0};
        count = 3;
        break;
    case ChordType::Power5th:
        rawIntervals = {0, 7, 12, 0, 0};
        count = 3;
        break;
    case ChordType::OctaveStack:
        rawIntervals = {-12, 0, 12, 0, 0};
        count = 3;
        break;
    case ChordType::GamelanKempyung:
        // Traditional Javanese/Balinese Kempyung + Gembyang interval voicing (~5th + octave)
        rawIntervals = {0, 8, 12, 0, 0};
        count = 3;
        break;
    }

    const int inv = std::clamp(config_.inversion, 0, 3);
    for (int i = 0; i < count; ++i) {
        int semi = root + rawIntervals[static_cast<size_t>(i)];
        if (i < inv) semi += 12;
        if (config_.scale != SequencerScale::Chromatic &&
            config_.chord_type != ChordType::Power5th &&
            config_.chord_type != ChordType::OctaveStack) {
            // Snap upper chord tones gently to active scale
            const float norm = std::clamp(static_cast<float>(semi - 24) / 72.0f, 0.0f, 1.0f);
            semi = (i == 0) ? semi
                            : static_cast<int>(quantizePitchToScale(
                                  norm, 24, 96, static_cast<uint8_t>(config_.root_note),
                                  config_.scale, 0x0FFFu));
            // Ensure chord tones ascend monotonically
            if (i > 0 && semi <= static_cast<int>(outPitches[static_cast<size_t>(i - 1)])) {
                semi = std::min(127, static_cast<int>(outPitches[static_cast<size_t>(i - 1)]) + 3);
            }
        }
        outPitches[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(semi, 0, 127));
    }
    return count;
}

void ChorderEngine::processBlock(uint64_t startTick, uint64_t endTick,
                                 const std::vector<ScheduledMidiEvent>& inEvents,
                                 std::vector<ScheduledMidiEvent>& outEvents) {
    outEvents.clear();

    // Emit any strummed events scheduled from earlier blocks that fall into [startTick, endTick)
    for (auto it = delayed_queue_.begin(); it != delayed_queue_.end();) {
        if (it->execute_tick < endTick) {
            if (it->execute_tick < startTick) it->execute_tick = startTick;
            outEvents.push_back(*it);
            it = delayed_queue_.erase(it);
        } else {
            ++it;
        }
    }

    for (const ScheduledMidiEvent& ev : inEvents) {
        if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
            std::array<uint8_t, 5> pitches{};
            const int count = buildChordPitches(ev.data1, pitches);

            // Store mapping so NoteOff releases the exact same chord pitches even if scale changes
            size_t slot = 0;
            for (size_t s = 0; s < active_chords_.size(); ++s) {
                if (!active_chords_[s].active || active_chords_[s].input_note == ev.data1) {
                    slot = s;
                    break;
                }
            }
            active_chords_[slot].active = true;
            active_chords_[slot].input_note = ev.data1;
            active_chords_[slot].count = static_cast<uint8_t>(count);
            active_chords_[slot].pitches = pitches;

            float velMul = 1.0f;
            for (int c = 0; c < count; ++c) {
                ScheduledMidiEvent cev = ev;
                cev.data1 = pitches[static_cast<size_t>(c)];
                cev.data2 = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(ev.data2 * velMul)), 1, 127));
                cev.execute_tick =
                    ev.execute_tick + static_cast<uint64_t>(c * std::max(0, config_.strum_ticks));
                cev.voice_id = static_cast<uint16_t>((ev.voice_id * 8 + c) & 0xFFFFu);

                if (cev.execute_tick < endTick) {
                    outEvents.push_back(cev);
                } else {
                    delayed_queue_.push_back(cev);
                }
                velMul *= config_.vel_scale;
            }
        } else if (ev.type == ScheduledMidiEvent::Type::NoteOff ||
                   (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 == 0)) {
            bool found = false;
            for (ActiveChordMap& cm : active_chords_) {
                if (cm.active && cm.input_note == ev.data1) {
                    found = true;
                    for (uint8_t c = 0; c < cm.count; ++c) {
                        ScheduledMidiEvent offEv = ev;
                        offEv.type = ScheduledMidiEvent::Type::NoteOff;
                        offEv.data1 = cm.pitches[c];
                        offEv.data2 = 0;
                        offEv.execute_tick =
                            ev.execute_tick +
                            static_cast<uint64_t>(c * std::max(0, config_.strum_ticks));
                        if (offEv.execute_tick < endTick) outEvents.push_back(offEv);
                        else delayed_queue_.push_back(offEv);
                    }
                    cm.active = false;
                    break;
                }
            }
            if (!found) {
                outEvents.push_back(ev);
            }
        } else {
            outEvents.push_back(ev);
        }
    }

    std::sort(outEvents.begin(), outEvents.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
}

ChorderConfig chorderConfigFromJson(const json& params) {
    ChorderConfig cfg;
    const std::string ct = paramStr(params, "chord_type", "triad");
    if (ct == "seventh") cfg.chord_type = ChordType::Seventh;
    else if (ct == "ninth") cfg.chord_type = ChordType::Ninth;
    else if (ct == "sus4") cfg.chord_type = ChordType::Sus4;
    else if (ct == "power_5th") cfg.chord_type = ChordType::Power5th;
    else if (ct == "octave_stack") cfg.chord_type = ChordType::OctaveStack;
    else if (ct == "gamelan_kempyung") cfg.chord_type = ChordType::GamelanKempyung;
    else cfg.chord_type = ChordType::Triad;

    cfg.scale = parseSequencerScale(paramStr(params, "scale", "minor"));
    cfg.root_note =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "root_note", 0.0f))), 0, 11);
    cfg.inversion =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "inversion", 0.0f))), 0, 3);
    cfg.strum_ticks =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "strum", 0.0f))), 0, 120);
    cfg.vel_scale = std::clamp(paramNum(params, "vel_scale", 0.88f), 0.5f, 1.15f);
    return cfg;
}

// ============================================================================
// 2. ArpeggiatorEngine
// ============================================================================

void ArpeggiatorEngine::reset() {
    held_.clear();
    pending_offs_.clear();
    last_evaluated_tick_ = 0;
    has_last_tick_ = false;
    arp_step_counter_ = 0;
    last_mod_ = 0.0f;
}

void ArpeggiatorEngine::processBlock(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                     const std::vector<ScheduledMidiEvent>& inEvents,
                                     std::vector<ScheduledMidiEvent>& outEvents,
                                     float& outModLevel) {
    outEvents.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) startTick = last_evaluated_tick_;
        else reset();
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) last_evaluated_tick_ = endTick;

    // Emit due NoteOffs
    for (auto it = pending_offs_.begin(); it != pending_offs_.end();) {
        if (it->execute_tick < endTick) {
            if (it->execute_tick < startTick) it->execute_tick = startTick;
            outEvents.push_back(*it);
            it = pending_offs_.erase(it);
        } else {
            ++it;
        }
    }

    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const uint32_t barTicks = safePpq * 4u;
    const uint32_t stepTicks =
        std::max<uint32_t>(12u, barTicks / static_cast<uint32_t>(stepsPerBar));
    // Latch short notes for at least 1 beat so step-sequenced chords arpeggiate smoothly
    const uint64_t minLatchTicks = safePpq;

    for (const ScheduledMidiEvent& ev : inEvents) {
        if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
            bool updated = false;
            for (HeldNote& h : held_) {
                if (h.pitch == ev.data1) {
                    h.velocity = ev.data2;
                    h.physically_held = true;
                    h.expire_tick = ev.execute_tick + minLatchTicks;
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                if (held_.size() >= 12) held_.erase(held_.begin());
                held_.push_back(
                    HeldNote{ev.data1, ev.data2, ev.execute_tick + minLatchTicks, true});
            }
        } else if (ev.type == ScheduledMidiEvent::Type::NoteOff ||
                   (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 == 0)) {
            for (HeldNote& h : held_) {
                if (h.pitch == ev.data1) h.physically_held = false;
            }
        }
    }

    // Prune expired un-held notes
    held_.erase(std::remove_if(held_.begin(), held_.end(),
                               [&](const HeldNote& h) {
                                   return !h.physically_held && startTick >= h.expire_tick;
                               }),
                held_.end());

    if (endTick <= startTick || held_.empty()) {
        outModLevel = last_mod_;
        return;
    }

    // Build expanded pitch list across octaves
    std::vector<HeldNote> sorted = held_;
    if (config_.mode != ArpMode::AsPlayed) {
        std::sort(sorted.begin(), sorted.end(),
                  [](const HeldNote& a, const HeldNote& b) { return a.pitch < b.pitch; });
    }

    const int octs = std::clamp(config_.octaves, 1, 4);
    std::vector<std::pair<uint8_t, uint8_t>> pool;
    pool.reserve(sorted.size() * static_cast<size_t>(octs));
    for (int o = 0; o < octs; ++o) {
        for (const HeldNote& h : sorted) {
            const int p = std::clamp(static_cast<int>(h.pitch) + o * 12, 0, 127);
            pool.emplace_back(static_cast<uint8_t>(p), h.velocity);
        }
    }

    if (pool.empty()) {
        outModLevel = last_mod_;
        return;
    }

    const uint64_t firstStep = (startTick > stepTicks) ? ((startTick - stepTicks) / stepTicks) : 0u;
    const uint64_t lastStep = (endTick / stepTicks) + 1u;

    for (uint64_t sIdx = firstStep; sIdx <= lastStep; ++sIdx) {
        const int64_t swingTicks =
            (sIdx & 1u)
                ? static_cast<int64_t>(std::llround(config_.swing * stepTicks * 0.5f))
                : 0;
        const uint64_t onTick = static_cast<uint64_t>(
            std::max<int64_t>(0, static_cast<int64_t>(sIdx * stepTicks) + swingTicks));
        if (onTick < startTick || onTick >= endTick) continue;

        const uint32_t gateTicks = std::max<uint32_t>(
            6u, static_cast<uint32_t>(std::lround(stepTicks * std::clamp(config_.gate, 0.1f, 0.98f))));
        const size_t N = pool.size();

        if (config_.mode == ArpMode::ChordPulse) {
            for (size_t k = 0; k < sorted.size(); ++k) {
                ScheduledMidiEvent onEv;
                onEv.execute_tick = onTick;
                onEv.type = ScheduledMidiEvent::Type::NoteOn;
                onEv.data1 = sorted[k].pitch;
                onEv.data2 = sorted[k].velocity;
                outEvents.push_back(onEv);

                ScheduledMidiEvent offEv = onEv;
                offEv.execute_tick = onTick + gateTicks;
                offEv.type = ScheduledMidiEvent::Type::NoteOff;
                offEv.data2 = 0;
                if (offEv.execute_tick < endTick) outEvents.push_back(offEv);
                else pending_offs_.push_back(offEv);
            }
            last_mod_ = 0.85f;
            continue;
        }

        size_t pick = 0;
        switch (config_.mode) {
        case ArpMode::Down:
            pick = (N - 1) - (static_cast<size_t>(sIdx) % N);
            break;
        case ArpMode::UpDown: {
            if (N <= 1) {
                pick = 0;
            } else {
                const size_t cycle = 2 * N - 2;
                const size_t pos = static_cast<size_t>(sIdx) % cycle;
                pick = (pos < N) ? pos : (cycle - pos);
            }
            break;
        }
        case ArpMode::Random:
            pick = static_cast<size_t>(hashU32(static_cast<uint32_t>(sIdx * 2654435761u)) % N);
            break;
        case ArpMode::Up:
        case ArpMode::AsPlayed:
        default:
            pick = static_cast<size_t>(sIdx) % N;
            break;
        }

        const auto [pitch, vel] = pool[pick];
        ScheduledMidiEvent onEv;
        onEv.execute_tick = onTick;
        onEv.type = ScheduledMidiEvent::Type::NoteOn;
        onEv.data1 = pitch;
        onEv.data2 = vel;
        onEv.voice_id = static_cast<uint16_t>(sIdx & 0xFFFFu);
        outEvents.push_back(onEv);

        ScheduledMidiEvent offEv = onEv;
        offEv.execute_tick = onTick + gateTicks;
        offEv.type = ScheduledMidiEvent::Type::NoteOff;
        offEv.data2 = 0;
        if (offEv.execute_tick < endTick) outEvents.push_back(offEv);
        else pending_offs_.push_back(offEv);

        last_mod_ = std::clamp(static_cast<float>(pitch - 36) / 48.0f, 0.1f, 1.0f);
    }

    std::sort(outEvents.begin(), outEvents.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
    outModLevel = last_mod_;
}

ArpeggiatorConfig arpeggiatorConfigFromJson(const json& params) {
    ArpeggiatorConfig cfg;
    const std::string m = paramStr(params, "mode", "up");
    if (m == "down") cfg.mode = ArpMode::Down;
    else if (m == "up_down") cfg.mode = ArpMode::UpDown;
    else if (m == "random") cfg.mode = ArpMode::Random;
    else if (m == "as_played") cfg.mode = ArpMode::AsPlayed;
    else if (m == "chord_pulse") cfg.mode = ArpMode::ChordPulse;
    else cfg.mode = ArpMode::Up;

    cfg.interval = drumStepIntervalFromString(paramStr(params, "interval", "16n"));
    cfg.octaves = std::clamp(static_cast<int>(std::lround(paramNum(params, "octaves", 2.0f))), 1, 4);
    cfg.gate = std::clamp(paramNum(params, "gate", 0.65f), 0.10f, 0.98f);
    cfg.swing = std::clamp(paramNum(params, "swing", 0.0f), 0.0f, 0.65f);
    return cfg;
}

// ============================================================================
// 3. NoteEchoEngine (MIDI Echo + Ratchet + Chance + Humanize)
// ============================================================================

void NoteEchoEngine::processBlock(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                  const std::vector<ScheduledMidiEvent>& inEvents,
                                  std::vector<ScheduledMidiEvent>& outEvents) {
    outEvents.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const uint32_t echoDelayTicks =
        std::max<uint32_t>(24u, (safePpq * 4u) / static_cast<uint32_t>(stepsPerBar));

    auto nextR01 = [&]() -> float {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(rng_ & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    };

    for (const ScheduledMidiEvent& ev : inEvents) {
        if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
            if (config_.chance < 0.999f && nextR01() > config_.chance) {
                continue;
            }

            const int ratchets = std::clamp(config_.ratchet, 1, 6);
            const uint32_t ratchetSubTicks =
                std::max<uint32_t>(12u, (safePpq / 4u) / static_cast<uint32_t>(ratchets));

            // 1. Direct + Ratchet subdivisions
            for (int r = 0; r < ratchets; ++r) {
                const int64_t jitterTicks =
                    (config_.humanize > 0.001f)
                        ? static_cast<int64_t>((nextR01() * 2.0f - 1.0f) * config_.humanize * 24.0f)
                        : 0;
                const uint64_t onTick = static_cast<uint64_t>(std::max<int64_t>(
                    static_cast<int64_t>(startTick),
                    static_cast<int64_t>(ev.execute_tick) +
                        static_cast<int64_t>(r * ratchetSubTicks) + jitterTicks));

                const float velJit =
                    1.0f + (nextR01() * 2.0f - 1.0f) * config_.humanize * 0.15f;
                const uint8_t vel = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(ev.data2 * velJit)), 1, 127));

                ScheduledMidiEvent rOn = ev;
                rOn.execute_tick = onTick;
                rOn.data2 = vel;
                scheduled_queue_.push_back(rOn);

                if (ratchets > 1) {
                    ScheduledMidiEvent rOff = rOn;
                    rOff.type = ScheduledMidiEvent::Type::NoteOff;
                    rOff.data2 = 0;
                    rOff.execute_tick = onTick + std::max<uint32_t>(6u, ratchetSubTicks * 2u / 3u);
                    scheduled_queue_.push_back(rOff);
                }
            }

            // 2. MIDI Delay Echoes with velocity decay & optional pitch transposition cascade
            const int echoes = std::clamp(config_.echoes, 0, 8);
            float echoVel = static_cast<float>(ev.data2);
            int echoPitch = static_cast<int>(ev.data1);
            for (int e = 1; e <= echoes; ++e) {
                echoVel *= config_.vel_decay;
                echoPitch = std::clamp(echoPitch + config_.pitch_shift, 0, 127);
                const int intVel = static_cast<int>(std::lround(echoVel));
                if (intVel < 4) break;

                const uint64_t eOnTick =
                    ev.execute_tick + static_cast<uint64_t>(e) * echoDelayTicks;
                ScheduledMidiEvent eOn = ev;
                eOn.execute_tick = eOnTick;
                eOn.data1 = static_cast<uint8_t>(echoPitch);
                eOn.data2 = static_cast<uint8_t>(std::clamp(intVel, 1, 127));
                scheduled_queue_.push_back(eOn);

                ScheduledMidiEvent eOff = eOn;
                eOff.type = ScheduledMidiEvent::Type::NoteOff;
                eOff.data2 = 0;
                eOff.execute_tick = eOnTick + std::max<uint32_t>(12u, echoDelayTicks / 2u);
                scheduled_queue_.push_back(eOff);
            }
        } else {
            scheduled_queue_.push_back(ev);
        }
    }

    for (auto it = scheduled_queue_.begin(); it != scheduled_queue_.end();) {
        if (it->execute_tick < endTick) {
            if (it->execute_tick < startTick) it->execute_tick = startTick;
            outEvents.push_back(*it);
            it = scheduled_queue_.erase(it);
        } else {
            ++it;
        }
    }

    // Cap queue size against pathological feedback
    if (scheduled_queue_.size() > 512) {
        scheduled_queue_.erase(scheduled_queue_.begin(), scheduled_queue_.begin() + 256);
    }

    std::sort(outEvents.begin(), outEvents.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
}

NoteEchoConfig noteEchoConfigFromJson(const json& params) {
    NoteEchoConfig cfg;
    cfg.echoes = std::clamp(static_cast<int>(std::lround(paramNum(params, "echoes", 3.0f))), 0, 8);
    cfg.interval = drumStepIntervalFromString(paramStr(params, "interval", "8nt"));
    cfg.vel_decay = std::clamp(paramNum(params, "vel_decay", 0.68f), 0.20f, 0.95f);
    cfg.pitch_shift = std::clamp(
        static_cast<int>(std::lround(paramNum(params, "pitch_shift", 0.0f))), -12, 12);
    cfg.ratchet =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "ratchet", 1.0f))), 1, 6);
    cfg.chance = std::clamp(paramNum(params, "chance", 1.0f), 0.0f, 1.0f);
    cfg.humanize = std::clamp(paramNum(params, "humanize", 0.08f), 0.0f, 1.0f);
    return cfg;
}

// ============================================================================
// 4. BouncingBallsEngine (Physics Gravity MIDI Generator)
// ============================================================================

BouncingBallsEngine::BouncingBallsEngine() { resetBalls(); }

void BouncingBallsEngine::resetBalls() {
    for (int i = 0; i < kMaxBouncingBalls; ++i) {
        // Stagger initial drop heights from 0.35 to 1.0 for immediate polyrhythmic phasing
        balls_[static_cast<size_t>(i)].y = 0.35f + 0.65f * (static_cast<float>(i + 1) / kMaxBouncingBalls);
        balls_[static_cast<size_t>(i)].vy = 0.0f;
    }
}

void BouncingBallsEngine::configure(const BouncingBallsConfig& cfg) {
    config_ = cfg;
}

uint8_t BouncingBallsEngine::pitchForBall(int ballIdx) const {
    if (config_.drum_mode) {
        return static_cast<uint8_t>(ballIdx % 8); // Maps directly to DrumPlayer pads 0..7!
    }
    const uint8_t basePitch =
        static_cast<uint8_t>(std::clamp(config_.octave * 12 + config_.root_note, 12, 96));
    const float norm =
        static_cast<float>(ballIdx) / static_cast<float>(std::max(1, config_.num_balls - 1));
    return quantizePitchToScale(norm, basePitch,
                                static_cast<uint8_t>(std::min(120, basePitch + 24)),
                                static_cast<uint8_t>(config_.root_note), config_.scale, 0x0FFFu);
}

float BouncingBallsEngine::ballHeightAtBeat(int ballIdx, double beat) const {
    const int n = std::clamp(config_.num_balls, 1, kMaxBouncingBalls);
    if (ballIdx < 0 || ballIdx >= n) return 0.0f;
    const double cycleBeats = std::max(1.0, static_cast<double>(config_.sync_bars * 4));
    const double localBeat = std::fmod(std::max(0.0, beat), cycleBeats);
    const double period0 = (0.75 + 0.28 * ballIdx) / std::sqrt(std::max(0.2f, config_.gravity));
    double t = localBeat;
    double p = period0;
    double h = 1.0;
    for (int bounce = 0; bounce < 16; ++bounce) {
        if (t < p) {
            const double u = (bounce == 0) ? (t / p) : ((t / p) * 2.0 - 1.0);
            return static_cast<float>(std::clamp(h * (1.0 - u * u), 0.0, 1.0));
        }
        t -= p;
        p *= std::clamp(config_.bounciness, 0.35f, 0.96f);
        h *= (config_.bounciness * config_.bounciness);
        if (p < 0.08) {
            t = std::fmod(t, period0);
            p = period0;
            h = 1.0;
        }
    }
    return 0.0f;
}

void BouncingBallsEngine::evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                            std::vector<ScheduledMidiEvent>& outEvents,
                                            float& outModLevel) {
    outEvents.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) {
            startTick = last_evaluated_tick_;
        } else {
            resetBalls();
            pending_offs_.clear();
            last_cycle_index_ = UINT64_MAX;
        }
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) last_evaluated_tick_ = endTick;

    for (auto it = pending_offs_.begin(); it != pending_offs_.end();) {
        if (it->execute_tick < endTick) {
            if (it->execute_tick < startTick) it->execute_tick = startTick;
            outEvents.push_back(*it);
            it = pending_offs_.erase(it);
        } else {
            ++it;
        }
    }

    if (endTick <= startTick) {
        outModLevel = last_mod_;
        return;
    }

    const uint64_t cycleTicks =
        static_cast<uint64_t>(std::clamp(config_.sync_bars, 1, 8)) * safePpq * 4u;
    const int activeBalls = std::clamp(config_.num_balls, 1, kMaxBouncingBalls);
    const uint32_t stepSizeTicks = 16u; // Fine 1/60th-beat physics integration steps
    const float dtBeats = static_cast<float>(stepSizeTicks) / static_cast<float>(safePpq);
    const float accel = -config_.gravity * 3.2f;
    const float rest = std::clamp(config_.bounciness, 0.30f, 0.96f);

    // Advance one ball by one fixed physics step. Integrates on a beat-grid-aligned tick
    // lattice so block boundaries never drop or duplicate integration steps; pre-roll steps
    // update state without emitting MIDI events so the cycle phase stays deterministic.
    auto stepBall = [&](BallState& bs, int b, uint64_t tick, bool emitEvents, float& maxY) {
        bs.vy += accel * dtBeats;
        bs.y += bs.vy * dtBeats;

        if (bs.y <= 0.0f) {
            bs.y = 0.0f;
            const float impactSpeed = std::fabs(bs.vy);
            bs.vy = impactSpeed * rest;

            // Re-drop from ceiling if bounce energy is exhausted
            if (bs.vy < 0.38f) {
                bs.y = 0.45f + 0.55f * (static_cast<float>(b + 1) / activeBalls);
                bs.vy = 0.0f;
            }

            if (emitEvents) {
                const float normVel = std::clamp(impactSpeed / 2.8f, 0.18f, 1.0f);
                const uint8_t midiVel = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(normVel * 127.0f)), 12, 127));
                const uint8_t pitch = pitchForBall(b);

                ScheduledMidiEvent onEv;
                onEv.execute_tick = tick;
                onEv.type = ScheduledMidiEvent::Type::NoteOn;
                onEv.channel = config_.drum_mode ? 9 : 0;
                onEv.data1 = pitch;
                onEv.data2 = midiVel;
                onEv.voice_id = static_cast<uint16_t>(b);
                outEvents.push_back(onEv);

                ScheduledMidiEvent offEv = onEv;
                offEv.type = ScheduledMidiEvent::Type::NoteOff;
                offEv.data2 = 0;
                offEv.execute_tick = onEv.execute_tick + (safePpq / 4u);
                if (offEv.execute_tick < endTick) outEvents.push_back(offEv);
                else pending_offs_.push_back(offEv);
            }
        }
        maxY = std::max(maxY, bs.y);
    };

    // Physics runs on absolute multiples of stepSizeTicks. Both the step size (16) and the
    // cycle length (sync_bars * 4 * ppq) divide evenly into the beat grid, so every cycle
    // starts at the same phase relative to the master transport beat.
    const uint64_t firstStep =
        ((startTick + stepSizeTicks - 1u) / stepSizeTicks) * stepSizeTicks;
    for (uint64_t tick = firstStep; tick < endTick; tick += stepSizeTicks) {
        const uint64_t curCycle = tick / cycleTicks;
        if (curCycle != last_cycle_index_) {
            last_cycle_index_ = curCycle;
            resetBalls();
            // Pre-roll from the cycle boundary to this step (e.g. when the clip starts
            // mid-cycle on a running master transport) so bar/cycle phase stays exact.
            const uint64_t cycleStart = curCycle * cycleTicks;
            float ignoredMax = 0.0f;
            for (uint64_t pre = cycleStart; pre < tick; pre += stepSizeTicks) {
                for (int b = 0; b < activeBalls; ++b)
                    stepBall(balls_[static_cast<size_t>(b)], b, pre, false, ignoredMax);
            }
        }

        float maxY = 0.0f;
        for (int b = 0; b < activeBalls; ++b)
            stepBall(balls_[static_cast<size_t>(b)], b, tick, true, maxY);
        last_mod_ = std::clamp(maxY, 0.0f, 1.0f);
    }

    std::sort(outEvents.begin(), outEvents.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
    outModLevel = last_mod_;
}

BouncingBallsConfig bouncingBallsConfigFromJson(const json& params) {
    BouncingBallsConfig cfg;
    cfg.num_balls = std::clamp(
        static_cast<int>(std::lround(paramNum(params, "balls", 4.0f))), 1, kMaxBouncingBalls);
    cfg.gravity = std::clamp(paramNum(params, "gravity", 1.25f), 0.2f, 4.0f);
    cfg.bounciness = std::clamp(paramNum(params, "bounciness", 0.78f), 0.30f, 0.96f);
    cfg.scale = parseSequencerScale(paramStr(params, "scale", "pentatonic"));
    cfg.root_note =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "root_note", 0.0f))), 0, 11);
    cfg.octave =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "octave", 3.0f))), 2, 6);
    cfg.drum_mode = paramBool(params, "drum_mode", false);
    cfg.sync_bars =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "sync_bars", 4.0f))), 1, 8);
    return cfg;
}

} // namespace rona::core
