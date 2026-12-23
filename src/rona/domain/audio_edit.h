#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

/// A warp anchor tying a source position (frame-accurate, in the decoded file's
/// timeline) to a musical beat inside the clip. Consecutive markers bound a segment
/// stretched independently to its beat span.
struct AudioWarpMarker {
    double source_frame = 0.0;
    double beat = 0.0;

    bool operator==(const AudioWarpMarker&) const = default;
};

/// One point of a clip-local volume/pan envelope. `beat` is relative to the clip start,
/// `value` is in the parameter's native domain (volume linear gain, pan -1..1), and
/// `curve` is the segment shape toward the next point.
struct AudioEnvelopePoint {
    double beat = 0.0;
    float value = 0.0f;
    float curve = 0.0f;

    bool operator==(const AudioEnvelopePoint&) const = default;
};

/// Clip-local amplitude shape in played beats. `identity` plays the clip unshaped.
struct AudioAdsr {
    double attack_beats = 0.0;
    double decay_beats = 0.0;
    double release_beats = 0.0;
    float sustain = 1.0f;

    bool operator==(const AudioAdsr&) const = default;

    bool isIdentity() const {
        return attack_beats <= 0.0 && decay_beats <= 0.0 && release_beats <= 0.0 &&
               sustain >= 1.0f;
    }

    /// Gain at clip-local beat `localBeat` of a clip `lengthBeats` long. Matches the
    /// shape later applied by the audio engine: attack ramps 0 -> 1 when a decay
    /// follows (straight to sustain when decay is 0), decay falls to sustain, release
    /// fades to 0 over the final `release_beats`.
    double gainAt(double localBeat, double lengthBeats) const {
        const auto sane = [](double v) { return std::isfinite(v) ? std::max(0.0, v) : 0.0; };
        const double attack = sane(attack_beats);
        const double decay = sane(decay_beats);
        const double release = sane(release_beats);
        const double sus = std::clamp(std::isfinite(sustain) ? static_cast<double>(sustain) : 1.0,
                                      0.0, 1.0);
        const double length = std::isfinite(lengthBeats) ? std::max(0.0, lengthBeats) : 0.0;
        const double t = std::isfinite(localBeat) ? std::max(0.0, localBeat) : 0.0;

        double g = sus;
        if (decay <= 0.0) {
            if (attack > 0.0 && t < attack) g = sus * (t / attack);
        } else if (t < attack) {
            g = attack > 0.0 ? t / attack : 0.0;
        } else if (t < attack + decay) {
            g = 1.0 - (1.0 - sus) * ((t - attack) / decay);
        }
        if (release > 0.0 && length > 0.0 && t > length - release)
            g *= std::max(0.0, (length - t) / release);
        return std::clamp(g, 0.0, 1.0);
    }

    /// Clamp the stages so attack+decay and release fit inside `lengthBeats`.
    AudioAdsr fitted(double lengthBeats) const {
        AudioAdsr a = *this;
        const double len = std::isfinite(lengthBeats) ? std::max(0.0, lengthBeats) : 0.0;
        a.sustain = std::clamp(std::isfinite(a.sustain) ? a.sustain : 1.0f, 0.0f, 1.0f);
        a.attack_beats = std::clamp(std::isfinite(a.attack_beats) ? a.attack_beats : 0.0, 0.0, len);
        a.decay_beats = std::clamp(std::isfinite(a.decay_beats) ? a.decay_beats : 0.0, 0.0,
                                   len - a.attack_beats);
        a.release_beats = std::clamp(std::isfinite(a.release_beats) ? a.release_beats : 0.0, 0.0,
                                     len - a.attack_beats - a.decay_beats);
        return a;
    }
};

/// Non-destructive audio-editor state for one clip.
///
/// Canonical editor geometry is frame/beat:
/// - unwarped clips play source frames [source_offset_frames, +source_length_frames)
///   (source_length_frames == 0 means to the end of the file);
/// - warped clips map warp_markers between source frames and clip-local beats, with
///   an optional played window [warp_play_start, warp_play_end] in beats.
/// Existing Clip::in_point / out_point stay in seconds for legacy projects and are
/// converted at the editor boundary; peak/warp caches are derived data and never stored.
struct ClipAudioEdit {
    double source_sample_rate = 0.0;
    int64_t source_frames = 0;
    double source_offset_frames = 0.0;
    int64_t source_length_frames = 0; ///< 0 means to end of file
    double clip_length_beats = 0.0;

    bool warp_enabled = false;
    std::string warp_mode = "stretch"; ///< "stretch" (Bungee pitch-locked) or "re-pitch"
    double warp_bpm = 0.0;             ///< clip's own/detected tempo; 0 = unknown
    double warp_beats = 0.0;           ///< total warped length in beats; last marker wins
    double warp_play_start = 0.0;
    double warp_play_end = 0.0; ///< 0 = whole warp
    /// Loop cycle in beats anchored at warp_play_start. 0 = whole warp window (legacy);
    /// > 0 = explicit loop length kept on the beat grid (1 bar = 4 beats in 4/4).
    double warp_loop_beats = 0.0;
    std::vector<AudioWarpMarker> warp_markers;

    AudioAdsr adsr;
    std::vector<AudioEnvelopePoint> volume_envelope;
    std::vector<AudioEnvelopePoint> pan_envelope;

    bool operator==(const ClipAudioEdit&) const = default;
};

/// Clamp/normalize editor state read from a project or edited by a gesture.
inline void normalizeClipAudioEdit(ClipAudioEdit& edit) {
    const auto finiteOr = [](double value, double fallback) {
        return std::isfinite(value) ? value : fallback;
    };
    edit.source_sample_rate = std::max(0.0, finiteOr(edit.source_sample_rate, 0.0));
    edit.source_frames = std::max<int64_t>(0, edit.source_frames);
    edit.source_offset_frames = std::max(0.0, finiteOr(edit.source_offset_frames, 0.0));
    edit.source_length_frames = std::max<int64_t>(0, edit.source_length_frames);
    edit.clip_length_beats = std::max(0.0, finiteOr(edit.clip_length_beats, 0.0));
    if (edit.warp_mode.empty()) edit.warp_mode = "stretch";
    edit.warp_bpm = std::max(0.0, finiteOr(edit.warp_bpm, 0.0));
    edit.warp_beats = std::max(0.0, finiteOr(edit.warp_beats, 0.0));
    edit.warp_play_start = std::max(0.0, finiteOr(edit.warp_play_start, 0.0));
    edit.warp_play_end = std::max(0.0, finiteOr(edit.warp_play_end, 0.0));
    edit.warp_loop_beats = std::max(0.0, finiteOr(edit.warp_loop_beats, 0.0));

    auto& markers = edit.warp_markers;
    markers.erase(std::remove_if(markers.begin(), markers.end(),
                                 [](const AudioWarpMarker& m) {
                                     return !std::isfinite(m.source_frame) ||
                                            !std::isfinite(m.beat);
                                 }),
                  markers.end());
    for (auto& m : markers) {
        m.source_frame = std::max(0.0, m.source_frame);
        m.beat = std::max(0.0, m.beat);
    }
    std::stable_sort(markers.begin(), markers.end(),
                     [](const AudioWarpMarker& a, const AudioWarpMarker& b) {
                         return a.source_frame < b.source_frame;
                     });
    double prevBeat = 0.0;
    for (auto& m : markers) {
        if (m.beat < prevBeat) m.beat = prevBeat;
        prevBeat = m.beat;
    }
    if (markers.size() >= 2) edit.warp_beats = markers.back().beat;
    if (edit.warp_beats > 0.0) {
        edit.warp_play_start = std::clamp(edit.warp_play_start, 0.0,
                                          std::max(0.0, edit.warp_beats - 0.05));
        if (edit.warp_loop_beats > 0.0) {
            // Explicit loop length is authoritative: derive the played window end from it.
            edit.warp_loop_beats = std::min(edit.warp_loop_beats,
                                            std::max(0.0, edit.warp_beats - edit.warp_play_start));
            if (edit.warp_loop_beats >= 0.05) {
                edit.warp_play_end =
                    std::min(edit.warp_beats, edit.warp_play_start + edit.warp_loop_beats);
            } else {
                edit.warp_loop_beats = 0.0;
            }
        }
        if (edit.warp_play_end > 0.0)
            edit.warp_play_end = std::clamp(edit.warp_play_end,
                                            edit.warp_play_start + 0.05, edit.warp_beats);
    }

    const auto sanitizeEnvelope = [](std::vector<AudioEnvelopePoint>& points) {
        points.erase(std::remove_if(points.begin(), points.end(),
                                    [](const AudioEnvelopePoint& p) {
                                        return !std::isfinite(p.beat) || !std::isfinite(p.value) ||
                                               !std::isfinite(p.curve);
                                    }),
                     points.end());
        for (auto& p : points) p.beat = std::max(0.0, p.beat);
        std::stable_sort(points.begin(), points.end(),
                         [](const AudioEnvelopePoint& a, const AudioEnvelopePoint& b) {
                             return a.beat < b.beat;
                         });
    };
    sanitizeEnvelope(edit.volume_envelope);
    sanitizeEnvelope(edit.pan_envelope);

    const auto saneAdsr = [](double v) { return std::isfinite(v) ? std::max(0.0, v) : 0.0; };
    edit.adsr.attack_beats = saneAdsr(edit.adsr.attack_beats);
    edit.adsr.decay_beats = saneAdsr(edit.adsr.decay_beats);
    edit.adsr.release_beats = saneAdsr(edit.adsr.release_beats);
    edit.adsr.sustain = std::clamp(std::isfinite(edit.adsr.sustain) ? edit.adsr.sustain : 1.0f,
                                   0.0f, 1.0f);
}

/// Piecewise-linear source frame -> clip beat mapping. Clamps outside the marker range.
inline double audioWarpSourceToBeat(const std::vector<AudioWarpMarker>& markers,
                                     double sourceFrame) {
    if (markers.empty()) return 0.0;
    if (sourceFrame <= markers.front().source_frame || markers.size() == 1)
        return markers.front().beat;
    for (size_t i = 1; i < markers.size(); ++i) {
        const AudioWarpMarker& a = markers[i - 1];
        const AudioWarpMarker& b = markers[i];
        if (sourceFrame <= b.source_frame) {
            const double span = b.source_frame - a.source_frame;
            if (span <= 0.0) return b.beat;
            const double t = std::clamp((sourceFrame - a.source_frame) / span, 0.0, 1.0);
            return a.beat + (b.beat - a.beat) * t;
        }
    }
    return markers.back().beat;
}

/// Piecewise-linear clip beat -> source frame mapping. Clamps outside the marker range.
inline double audioWarpBeatToSource(const std::vector<AudioWarpMarker>& markers, double beat) {
    if (markers.empty()) return 0.0;
    if (beat <= markers.front().beat || markers.size() == 1)
        return markers.front().source_frame;
    for (size_t i = 1; i < markers.size(); ++i) {
        const AudioWarpMarker& a = markers[i - 1];
        const AudioWarpMarker& b = markers[i];
        if (beat <= b.beat) {
            const double span = b.beat - a.beat;
            if (span <= 0.0) return b.source_frame;
            const double t = std::clamp((beat - a.beat) / span, 0.0, 1.0);
            return a.source_frame + (b.source_frame - a.source_frame) * t;
        }
    }
    return markers.back().source_frame;
}

/// Effective recorded tempo of a warp marker map: how many beats the source spans per
/// minute at `sampleRate`. Returns 0 when the map cannot yield a tempo.
inline double audioWarpTempoBpm(const std::vector<AudioWarpMarker>& markers, double sampleRate) {
    if (markers.size() < 2 || !(sampleRate > 0.0)) return 0.0;
    const double frames = markers.back().source_frame - markers.front().source_frame;
    const double beats = markers.back().beat - markers.front().beat;
    if (!(frames > 0.0) || !(beats > 0.0)) return 0.0;
    return beats * 60.0 * sampleRate / frames;
}

/// Maps a position in the warped playback (seconds on the warp cache timeline rendered
/// at `bpm`) back to source-media seconds. Used to retime video frames to warped audio.
inline double audioWarpSourceSecondsAt(const std::vector<AudioWarpMarker>& markers,
                                       double playStart, double playEnd, double bpm,
                                       double cacheSeconds, double sourceSampleRate = 48000.0) {
    if (markers.size() < 2 || !(bpm > 0.0) || !(sourceSampleRate > 0.0) ||
        !std::isfinite(cacheSeconds))
        return cacheSeconds;
    const double total = markers.back().beat;
    if (!(total > 0.0)) return cacheSeconds;
    const double start = std::clamp(playStart, 0.0, total);
    double end = playEnd;
    if (!(end > start + 0.05) || end > total) end = total;
    const double beat =
        std::clamp(start + cacheSeconds * bpm / 60.0, start, std::max(start, end));
    return audioWarpBeatToSource(markers, beat) / sourceSampleRate;
}

/// Inverse of audioWarpSourceSecondsAt: maps a source-media position to the warp cache
/// timeline position (seconds at `bpm`) used by the audio engine clock.
inline double audioWarpCacheSecondsAtSource(const std::vector<AudioWarpMarker>& markers,
                                            double playStart, double playEnd, double bpm,
                                            double sourceSeconds,
                                            double sourceSampleRate = 48000.0) {
    if (markers.size() < 2 || !(bpm > 0.0) || !(sourceSampleRate > 0.0) ||
        !std::isfinite(sourceSeconds))
        return sourceSeconds;
    const double total = markers.back().beat;
    if (!(total > 0.0)) return sourceSeconds;
    const double start = std::clamp(playStart, 0.0, total);
    double end = playEnd;
    if (!(end > start + 0.05) || end > total) end = total;
    const double frame = sourceSeconds * sourceSampleRate;
    const double beat = std::clamp(audioWarpSourceToBeat(markers, frame), start,
                                   std::max(start, end));
    return (beat - start) * 60.0 / bpm;
}

/// True when the clip carries usable warp geometry: at least two markers spanning
/// source frames and musical beats, with warp switched on.
inline bool audioWarpValid(const ClipAudioEdit& edit) {
    if (!edit.warp_enabled || edit.warp_markers.size() < 2) return false;
    const AudioWarpMarker& first = edit.warp_markers.front();
    const AudioWarpMarker& last = edit.warp_markers.back();
    return std::isfinite(first.source_frame) && std::isfinite(first.beat) &&
           std::isfinite(last.source_frame) && std::isfinite(last.beat) &&
           last.source_frame > first.source_frame && last.beat > first.beat;
}

/// Effective end beat of the warped played window. `warp_play_end == 0` (or a value
/// that no longer exceeds the start) means whole warp.
inline double audioWarpPlayEnd(const ClipAudioEdit& edit) {
    if (edit.warp_markers.empty()) return std::max(0.0, edit.warp_beats);
    const double total = edit.warp_markers.back().beat > 0.0
                             ? edit.warp_markers.back().beat
                             : std::max(0.0, edit.warp_beats);
    const double start = std::clamp(edit.warp_play_start, 0.0, total);
    double end = edit.warp_play_end;
    if (!(end > start + 0.05) || end > total) end = total;
    return std::max(start, end);
}

/// Length of the warped played window in beats.
inline double audioWarpPlayLen(const ClipAudioEdit& edit) {
    const double start = std::clamp(edit.warp_play_start, 0.0,
                                    edit.warp_markers.empty()
                                        ? std::max(0.0, edit.warp_beats)
                                        : edit.warp_markers.back().beat);
    return std::max(0.0, audioWarpPlayEnd(edit) - start);
}

/// 4/4 convention used by the warp loop cycle selector.
inline constexpr double kWarpBarBeats = 4.0;

/// Total beat span of the marker map (0 when there are fewer than two markers).
inline double audioWarpTotalBeats(const ClipAudioEdit& edit) {
    if (edit.warp_markers.size() >= 2) return std::max(0.0, edit.warp_markers.back().beat);
    return std::max(0.0, edit.warp_beats);
}

/// Sets the warp loop cycle from `requestedBeats` (<= 0 = whole warp window). The loop
/// start is snapped to a whole beat and the length is clamped to the whole beats still
/// available in the marker map, so every loop wrap lands on the project beat grid.
/// Callers that own a sample trim should call audioWarpSyncTrimToWindow() afterwards.
inline bool audioWarpSetLoopBeats(ClipAudioEdit& edit, double requestedBeats) {
    if (edit.warp_markers.size() < 2) return false;
    const double total = edit.warp_markers.back().beat;
    if (!std::isfinite(total) || !(total > 0.05) || !std::isfinite(requestedBeats)) return false;
    edit.warp_beats = total;
    if (!(requestedBeats > 0.0)) {
        edit.warp_play_start = 0.0;
        edit.warp_play_end = 0.0;
        edit.warp_loop_beats = 0.0;
        normalizeClipAudioEdit(edit);
        return true;
    }
    double start = std::round(std::clamp(edit.warp_play_start, 0.0, total));
    if (start > total - 1.0 + 1e-6)
        start = std::max(0.0, std::floor(total - 1.0));
    double available = total - start;
    if (available < 1.0 - 1e-6) {
        start = std::max(0.0, std::floor(total - 1.0));
        available = total - start;
    }
    if (available < 1.0 - 1e-6) return false;
    const double loop = std::floor(std::min(requestedBeats, available) + 1e-6);
    if (!(loop >= 1.0)) return false;
    edit.warp_play_start = start;
    edit.warp_loop_beats = loop;
    edit.warp_play_end = std::min(total, start + loop);
    normalizeClipAudioEdit(edit);
    return true;
}

/// Sets an explicit warp loop window snapped to multiples of `snapBeats` (default 1.0 =
/// whole beats). `warp_loop_beats` becomes the exact window length in beats (or 0 + the
/// whole-warp sentinel when the whole warp is selected from beat 0).
inline bool audioWarpSetWindowBeats(ClipAudioEdit& edit, double startBeat, double endBeat,
                                    double snapBeats = 1.0) {
    if (edit.warp_markers.size() < 2) return false;
    const double total = edit.warp_markers.back().beat;
    if (!std::isfinite(total) || !(total > 0.05) || !std::isfinite(startBeat) ||
        !std::isfinite(endBeat))
        return false;
    double step = (std::isfinite(snapBeats) && snapBeats > 1e-6) ? snapBeats : 1.0;
    if (step > total) step = total;
    const double eps = 1e-6;
    auto floorStep = [step](double value) {
        return std::floor(value / step + 1e-9) * step;
    };
    auto roundStep = [step](double value) { return std::round(value / step) * step; };
    edit.warp_beats = total;
    double start = roundStep(std::clamp(startBeat, 0.0, total));
    if (start > total - step + eps) start = std::max(0.0, floorStep(total - step));
    double end = roundStep(std::clamp(endBeat, 0.0, total));
    const double maxEnd = floorStep(total);
    if (end > maxEnd + eps) end = maxEnd;
    if (end <= start + eps) end = std::min(total, start + step);
    if (end - start < step - eps) {
        if (start > eps) {
            start = std::max(0.0, start - step);
            end = std::min(total, start + step);
        } else {
            edit.warp_play_start = 0.0;
            edit.warp_play_end = 0.0;
            edit.warp_loop_beats = 0.0;
            normalizeClipAudioEdit(edit);
            return true;
        }
    }
    const bool whole = start <= 1e-4 && end >= total - 1e-3;
    edit.warp_play_start = whole ? 0.0 : start;
    if (whole) {
        edit.warp_play_end = 0.0;
        edit.warp_loop_beats = 0.0;
    } else {
        edit.warp_play_end = end;
        edit.warp_loop_beats = end - start;
    }
    normalizeClipAudioEdit(edit);
    return true;
}

/// Re-quantizes an explicit warp loop window to multiples of `snapBeats` (default whole
/// beats): start snapped, length rounded down to whole grid steps, clamped to the marker
/// total. No-op for legacy whole-warp windows (warp_loop_beats == 0).
inline bool audioWarpQuantizeLoopToBeats(ClipAudioEdit& edit, double snapBeats = 1.0) {
    if (edit.warp_markers.size() < 2) return false;
    if (!(edit.warp_loop_beats > 0.0)) return false;
    const double total = edit.warp_markers.back().beat;
    if (!(total > 0.05)) return false;
    double step = (std::isfinite(snapBeats) && snapBeats > 1e-6) ? snapBeats : 1.0;
    if (step > total) step = total;
    const double eps = 1e-6;
    auto floorStep = [step](double value) {
        return std::floor(value / step + 1e-9) * step;
    };
    auto roundStep = [step](double value) { return std::round(value / step) * step; };
    double start = roundStep(std::clamp(edit.warp_play_start, 0.0, total));
    if (start > total - step + eps) start = std::max(0.0, floorStep(total - step));
    double available = total - start;
    if (available < step - eps) {
        start = std::max(0.0, floorStep(total - step));
        available = total - start;
    }
    if (available < step - eps) return false;
    const double loop = floorStep(std::min(edit.warp_loop_beats, available) + 1e-9);
    if (!(loop >= step - eps)) return false;
    edit.warp_play_start = start;
    edit.warp_loop_beats = loop;
    edit.warp_play_end = std::min(total, start + loop);
    normalizeClipAudioEdit(edit);
    return true;
}

/// Played source frame range [start, end) for a warped clip.
inline bool audioWarpPlayedSourceRange(const ClipAudioEdit& edit, double& startFrame,
                                       double& endFrame) {
    if (edit.warp_markers.size() < 2) return false;
    const double total = edit.warp_markers.back().beat;
    const double start = std::clamp(edit.warp_play_start, 0.0, total);
    const double end = audioWarpPlayEnd(edit);
    if (!(end > start)) return false;
    startFrame = audioWarpBeatToSource(edit.warp_markers, start);
    endFrame = audioWarpBeatToSource(edit.warp_markers, end);
    if (endFrame < startFrame) std::swap(startFrame, endFrame);
    return endFrame > startFrame;
}

/// Sample trim bounds in source frames. `source_length_frames == 0` means to the end of
/// the decoded source when `source_frames` is known.
inline bool audioEditTrimFrames(const ClipAudioEdit& edit, double& startFrame,
                                double& endFrame) {
    const double total = static_cast<double>(std::max<int64_t>(0, edit.source_frames));
    if (!(total > 0.0)) return false;
    startFrame = std::clamp(edit.source_offset_frames, 0.0, total);
    const double length = edit.source_length_frames > 0
                              ? static_cast<double>(edit.source_length_frames)
                              : total - startFrame;
    if (!(length > 0.0)) return false;
    endFrame = std::clamp(startFrame + length, 0.0, total);
    return endFrame > startFrame;
}

/// Make the warped played window match the source sample trim: map the trim's frame
/// bounds through the marker map to clip beats. Sample trim is the single source of truth
/// shared by the Sample, Envelope, ADSR and Warp editor modes.
inline bool audioWarpSyncWindowToTrim(ClipAudioEdit& edit) {
    if (edit.warp_markers.size() < 2) return false;
    double startFrame = 0.0;
    double endFrame = 0.0;
    if (!audioEditTrimFrames(edit, startFrame, endFrame)) return false;
    const auto& markers = edit.warp_markers;
    const double firstFrame = markers.front().source_frame;
    const double lastFrame = markers.back().source_frame;
    startFrame = std::clamp(startFrame, firstFrame, lastFrame);
    endFrame = std::clamp(endFrame, firstFrame, lastFrame);
    if (!(endFrame > startFrame + 0.5)) return false;
    const double total = markers.back().beat;
    if (!(total > 0.05)) return false;
    double startBeat = std::clamp(audioWarpSourceToBeat(markers, startFrame), 0.0, total);
    double endBeat = std::clamp(audioWarpSourceToBeat(markers, endFrame), 0.0, total);
    if (endBeat < startBeat) std::swap(startBeat, endBeat);
    if (!(endBeat > startBeat + 0.05)) {
        endBeat = std::min(total, startBeat + 0.05);
        startBeat = std::max(0.0, endBeat - 0.05);
    }
    const bool whole = startBeat <= 1e-4 && endBeat >= total - 1e-4;
    edit.warp_play_start = startBeat;
    edit.warp_play_end = whole ? 0.0 : endBeat;
    edit.warp_beats = total;
    return true;
}

/// Inverse sync: derive the source sample trim frames from the warped played window.
/// Used when the user drags/edits the Warp trim brackets so the Sample/Envelope/ADSR
/// modes immediately show the same trimmed region.
inline bool audioWarpSyncTrimToWindow(ClipAudioEdit& edit) {
    if (edit.warp_markers.size() < 2) return false;
    const double total = edit.warp_markers.back().beat;
    if (!(total > 0.05)) return false;
    const double startBeat = std::clamp(edit.warp_play_start, 0.0, total);
    const double endBeat = audioWarpPlayEnd(edit);
    if (!(endBeat > startBeat + 0.05)) return false;
    double startFrame = audioWarpBeatToSource(edit.warp_markers, startBeat);
    double endFrame = audioWarpBeatToSource(edit.warp_markers, endBeat);
    if (endFrame < startFrame) std::swap(startFrame, endFrame);
    const double sourceTotal =
        static_cast<double>(std::max<int64_t>(0, edit.source_frames));
    if (sourceTotal > 0.0) {
        startFrame = std::clamp(startFrame, 0.0, sourceTotal);
        endFrame = std::clamp(endFrame, 0.0, sourceTotal);
    }
    startFrame = std::max(0.0, startFrame);
    endFrame = std::max(startFrame + 1.0, endFrame);
    if (sourceTotal > 0.0) endFrame = std::min(endFrame, sourceTotal);
    if (!(endFrame > startFrame)) return false;
    edit.source_offset_frames = startFrame;
    edit.source_length_frames =
        std::max<int64_t>(1, static_cast<int64_t>(std::llround(endFrame - startFrame)));
    edit.clip_length_beats = audioWarpPlayLen(edit);
    return true;
}

/// Two anchors spanning [startFrame, endFrame) at `bpm`, so the region's own tempo
/// maps linearly onto clip beats.
inline std::vector<AudioWarpMarker> audioWarpTempoMarkers(double startFrame, double endFrame,
                                                          double sampleRate, double bpm) {
    if (!(sampleRate > 0.0) || !(bpm > 0.0) || !(endFrame > startFrame) ||
        !std::isfinite(startFrame) || !std::isfinite(endFrame) || !std::isfinite(bpm))
        return {};
    const double beats = (endFrame - startFrame) / sampleRate * bpm / 60.0;
    if (!(beats > 0.0)) return {};
    return {{startFrame, 0.0}, {endFrame, beats}};
}

/// Initialise warp state from a source frame region at `bpm` (warp enabled, whole
/// region played).
inline bool audioWarpInitFromRange(ClipAudioEdit& edit, double startFrame, double endFrame,
                                   double sampleRate, double bpm) {
    std::vector<AudioWarpMarker> markers = audioWarpTempoMarkers(startFrame, endFrame, sampleRate, bpm);
    if (markers.size() < 2) return false;
    edit.warp_enabled = true;
    if (edit.warp_mode.empty()) edit.warp_mode = "stretch";
    edit.warp_bpm = bpm;
    edit.warp_markers = std::move(markers);
    edit.warp_beats = edit.warp_markers.back().beat;
    edit.warp_play_start = 0.0;
    edit.warp_play_end = 0.0;
    normalizeClipAudioEdit(edit);
    return true;
}

/// Change the clip's own tempo. Existing markers / played window scale their beats by
/// the tempo ratio so source anchors stay on the same audio. Returns false when there
/// was no usable marker map to scale (caller can rebuild from a region).
inline bool audioWarpSetBpm(ClipAudioEdit& edit, double newBpm) {
    if (!(newBpm > 0.0) || !std::isfinite(newBpm)) return false;
    const bool scale = edit.warp_markers.size() >= 2 && edit.warp_bpm > 0.0 &&
                       std::isfinite(edit.warp_bpm);
    if (scale) {
        const double ratio = newBpm / edit.warp_bpm;
        if (std::fabs(ratio - 1.0) > 1e-12) {
            for (AudioWarpMarker& marker : edit.warp_markers) marker.beat *= ratio;
            edit.warp_beats *= ratio;
            edit.warp_play_start *= ratio;
            if (edit.warp_play_end > 0.0) edit.warp_play_end *= ratio;
            if (edit.warp_loop_beats > 0.0) edit.warp_loop_beats *= ratio;
        }
        edit.warp_bpm = newBpm;
        normalizeClipAudioEdit(edit);
    }
    return scale;
}

/// Build a marker map pinning detected transients to beat positions from `base` (the
/// anchor map gives source -> beat). Beats snap to `gridBeats`; endpoints of `base`
/// are preserved and interior markers are replaced by the pinned transients.
inline std::vector<AudioWarpMarker> audioWarpPinTransients(
    const std::vector<AudioWarpMarker>& base, std::vector<double> transientFrames,
    double gridBeats = 0.25, size_t maxMarkers = 64) {
    if (base.size() < 2) return base;
    const AudioWarpMarker first = base.front();
    const AudioWarpMarker last = base.back();
    if (!(last.source_frame > first.source_frame) || !(last.beat > first.beat)) return base;
    if (!(gridBeats > 0.0) || maxMarkers < 3) gridBeats = 0.25;
    if (maxMarkers < 3) maxMarkers = 3;
    std::sort(transientFrames.begin(), transientFrames.end());
    std::vector<AudioWarpMarker> result;
    result.reserve(std::min(maxMarkers, transientFrames.size() + 2));
    result.push_back(first);
    const size_t interiorCap = maxMarkers - 2;
    double lastBeat = first.beat;
    for (double frame : transientFrames) {
        if (!std::isfinite(frame)) continue;
        if (frame <= first.source_frame + 1.0 || frame >= last.source_frame - 1.0) continue;
        double beat = std::round(audioWarpSourceToBeat(base, frame) / gridBeats) * gridBeats;
        if (beat <= lastBeat + 1e-4 || beat >= last.beat - 1e-4) continue;
        if (result.back().source_frame >= frame - 1.0) continue;
        result.push_back({frame, beat});
        lastBeat = beat;
        if (result.size() - 1 >= interiorCap) break;
    }
    result.push_back(last);
    return result;
}

/// True when the clip carries audio-editor state that requires the RONA audio engine to
/// own its audio (trim frame region, ADSR, clip envelopes, or warp). Untouched legacy clips
/// stay on the native OBS playback path.
inline bool clipUsesAudioEditor(const ClipAudioEdit& edit) {
    return edit.source_frames > 0 || edit.source_offset_frames > 0.0 ||
           edit.source_length_frames > 0 || edit.warp_enabled || !edit.warp_markers.empty() ||
           !edit.adsr.isIdentity() || !edit.volume_envelope.empty() ||
           !edit.pan_envelope.empty();
}

/// Evaluates a clip-local envelope at `beat`. Before the first point / after the last point
/// the nearest value holds; an empty envelope returns `fallback`. The segment's starting
/// point `curve` shapes interpolation (0 = linear).
inline float audioEnvelopeValue(const std::vector<AudioEnvelopePoint>& points, double beat,
                                float fallback) {
    if (points.empty()) return fallback;
    if (!std::isfinite(beat)) return fallback;
    if (beat <= points.front().beat) return points.front().value;
    for (size_t i = 1; i < points.size(); ++i) {
        const AudioEnvelopePoint& a = points[i - 1];
        const AudioEnvelopePoint& b = points[i];
        if (beat <= b.beat) {
            const double span = b.beat - a.beat;
            if (span <= 1e-12) return b.value;
            double t = std::clamp((beat - a.beat) / span, 0.0, 1.0);
            const double curve = std::clamp(static_cast<double>(a.curve), -2.0, 2.0);
            if (std::fabs(curve) > 1e-6) t = std::pow(t, std::exp2(curve));
            return static_cast<float>(static_cast<double>(a.value) +
                                      (static_cast<double>(b.value) - a.value) * t);
        }
    }
    return points.back().value;
}

// JSON (de)serializers live in model.cpp with the rest of the project model.
void to_json(nlohmann::json& j, const AudioWarpMarker& v);
void from_json(const nlohmann::json& j, AudioWarpMarker& v);
void to_json(nlohmann::json& j, const AudioEnvelopePoint& v);
void from_json(const nlohmann::json& j, AudioEnvelopePoint& v);
void to_json(nlohmann::json& j, const AudioAdsr& v);
void from_json(const nlohmann::json& j, AudioAdsr& v);
void to_json(nlohmann::json& j, const ClipAudioEdit& v);
void from_json(const nlohmann::json& j, ClipAudioEdit& v);

void to_json(nlohmann::json& j, const ClipAudioEdit& edit);
void from_json(const nlohmann::json& j, ClipAudioEdit& edit);

} // namespace rona::core
