#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace syntetika::media {

/// Musical position mapping of a media asset. The beat grid belongs to the asset, not to
/// a deck instance: two decks can play the same track at different positions and tempos.
struct BeatGrid {
    double bpm = 0.0;              ///< source-timeline BPM; <= 0 means no grid yet
    double firstBeatSeconds = 0.0; ///< source time of beat 0
    double beatsPerBar = 4.0;

    bool valid() const { return std::isfinite(bpm) && bpm > 0.01; }
    double secondsPerBeat() const { return valid() ? 60.0 / bpm : 0.0; }

    double beatAt(double seconds) const {
        const double spb = secondsPerBeat();
        return spb > 0.0 ? (seconds - firstBeatSeconds) / spb : 0.0;
    }

    double secondsAt(double beat) const {
        const double spb = secondsPerBeat();
        return spb > 0.0 ? firstBeatSeconds + beat * spb : 0.0;
    }

    /// Seconds occupied by one grid step (`beatsStep` beats). 0 when the grid is invalid.
    double gridStepSeconds(double beatsStep) const {
        const double spb = secondsPerBeat();
        return (spb > 0.0 && beatsStep > 0.0) ? beatsStep * spb : 0.0;
    }

    /// Snaps a source time to the nearest grid line anchored at `anchorSeconds`.
    double snapSeconds(double seconds, double beatsStep, double anchorSeconds) const {
        const double step = gridStepSeconds(beatsStep);
        if (step <= 0.0) return seconds;
        return anchorSeconds + std::round((seconds - anchorSeconds) / step) * step;
    }
};

/// Warp marker mapping a beat on the project/beat timeline to a source-media second.
struct WarpMarker {
    double sourceSeconds = 0.0;
    double beat = 0.0;
    bool operator==(const WarpMarker&) const = default;
};

/// Metadata that travels with a media asset (portable beside the file or in a library).
/// Runtime deck state (playing/position/tempo/active loop) is kept in MediaDeck instead.
struct AssetMetadata {
    int schemaVersion = 1;
    BeatGrid beatGrid;
    std::vector<WarpMarker> warpMarkers;
    double trimInSeconds = 0.0;
    double trimOutSeconds = -1.0;
    double cueSeconds = -1.0;
    std::vector<double> hotCues;
    std::string waveformCacheKey;

    bool hasWarpMap() const { return !warpMarkers.empty(); }
    bool operator==(const AssetMetadata&) const = default;
};

/// Immutable-ish description of a media file known to the core. Decoders attach to it
/// through host adapters; the core itself never links FFmpeg or OBS.
struct MediaAsset {
    uint64_t id = 0;
    std::string path;
    double durationSeconds = 0.0;
    double sampleRate = 48000.0;
    double fps = 0.0;
    bool hasAudio = true;
    bool hasVideo = false;

    bool valid() const { return !path.empty(); }
    bool audioOnly() const { return hasAudio && !hasVideo; }
    bool operator==(const MediaAsset&) const = default;
};

} // namespace syntetika::media
