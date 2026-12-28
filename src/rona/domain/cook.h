#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rona/domain/timeline.h"

namespace rona::core {

using json = nlohmann::json;

struct Clip;
struct LayerInstrumentSpec;

/// Recipe parameters that affect the baked output. The cook key covers both the visual
/// clip definition and this recipe, so changing resolution, FPS, BPM, cycle length or
/// codec marks an existing cook stale (`NeedsRecook`).
struct CookRecipe {
    int width = 1920;
    int height = 1080;
    double fps = 60.0;
    double bpm = 120.0;
    int64_t length_ticks = 4 * static_cast<int64_t>(kTimelinePpq);
    std::string codec = "hapq";
    /// Optional hash of the layer instrument whose audio is baked with the clip (MIDI clip
    /// routed to a layer synth/VST). Empty for visual-only cooks and clip-internal audio so
    /// legacy cook keys stay unchanged.
    std::string audio_context_hash;

    bool operator==(const CookRecipe&) const = default;
};

/// Derived metadata stored on a clip for the Freeze/Cook cache. The actual baked file
/// lives in the cache directory, never inside the .rona archive. `enabled` is the frozen
/// flag; `cook_key` identifies the clip definition + recipe the file was baked from.
struct CookMeta {
    bool enabled = false;
    std::string cook_key;
    /// Relative file name inside the project's cook cache directory (e.g. "42-<key>.mov").
    std::string file;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int64_t frames = 0;
    double duration_secs = 0.0;
    int64_t length_ticks = 0;
    double baked_bpm = 0.0;
    std::string codec;
    std::string created_at;
    bool loop = true;
    /// Baked audio sidecar (raw interleaved stereo float32 @ 48 kHz, same format as the
    /// native PcmClip cache) and its metadata. Visual-only cooks leave these empty/false.
    bool has_audio = false;
    std::string audio_file;
    int64_t audio_frames = 0;
    int audio_sample_rate = 0;
    std::string audio_context_hash;

    bool operator==(const CookMeta&) const = default;
};

void to_json(json& j, const CookMeta& v);
void from_json(const json& j, CookMeta& v);

/// Runtime status derived from CookMeta + current key + cache contents. Never persisted
/// as authoritative state, so a deleted cache or edited clip always resolves correctly.
enum class CookStatus {
    Live,
    Cooked,
    NeedsRecook,
    Missing,
};

const char* cookStatusToString(CookStatus status);
CookStatus cookStatusFromString(const std::string& value);

/// Reconstructs the exact recipe stored in `CookMeta` (aligned dimensions, baked BPM and
/// cycle length) so runtime/UI can recompute `cookKeyFor()` and detect stale cooks.
CookRecipe cookRecipeFromMeta(const CookMeta& meta);

/// Duration and frame count of a cook cycle. Ticks are musical (PPQ 1920), BPM converts
/// them to seconds, FPS converts seconds to frames. Returns 0 for invalid inputs.
double cookDurationSeconds(int64_t lengthTicks, double bpm);
int64_t cookFrameCount(int64_t lengthTicks, double bpm, double fps);

/// Deterministic FNV-1a hash of the visual clip definition + recipe + referenced asset
/// contents. Volatile/non-visual fields (id, name, color, playhead, trigger/autopilot,
/// transition settings, and cook metadata itself) are excluded so renaming or triggering a
/// clip does not invalidate its cook. Relative media paths are resolved against
/// `projectDir` when provided.
std::string cookKeyFor(const Clip& clip, const CookRecipe& recipe,
                       const std::string& projectDir = {});

/// Project cache key derived from the project path (stem + path hash), or "unsaved".
std::string cookProjectKey(const std::string& projectPath);
/// `<cacheRoot>/Cooked/<projectKey>`.
std::string cookDirectory(const std::string& cacheRoot, const std::string& projectPath);
/// Portable cache file name: `<clipId>-<cookKey>.mov`.
std::string cookFileName(uint64_t clipId, const std::string& cookKey);
/// Full cache path for one clip cook.
std::string cookPathFor(const std::string& cacheRoot, const std::string& projectPath,
                        uint64_t clipId, const std::string& cookKey);
/// Baked audio sidecar name/path: `<clipId>-<cookKey>.f32` (interleaved stereo f32 @ 48k).
std::string cookAudioFileName(uint64_t clipId, const std::string& cookKey);
std::string cookAudioPathFor(const std::string& cacheRoot, const std::string& projectPath,
                             uint64_t clipId, const std::string& cookKey);

/// What a clip can bake: visual node output (HAP) and/or audio output (node graph audio,
/// MIDI clip through a layer instrument, or a clip-level instrument node).
struct CookCapabilities {
    bool visual = false;
    bool audio = false;
    bool any() const { return visual || audio; }
};
CookCapabilities cookCapabilitiesForClip(const Clip& clip,
                                         const LayerInstrumentSpec& layerInstrument);

/// Stable hash of the layer instrument definition that contributes audio to a cook; empty
/// when the instrument cannot be baked (inactive, none, node, or midi_out).
std::string cookAudioContextKey(const LayerInstrumentSpec& layerInstrument);

/// Resolves the effective status of a clip's cook metadata. A disabled meta is always
/// Live; an enabled meta with a different key is NeedsRecook; otherwise every cached file
/// it references (video and/or audio) must exist, else Missing.
CookStatus evaluateCookStatus(const CookMeta& meta, const std::string& currentKey,
                              const std::string& cacheDir);

struct CookCleanupResult {
    int removed_files = 0;
    int kept_files = 0;
    uint64_t freed_bytes = 0;
};

/// Removes files inside `directory` that are not referenced by any `keep` meta's `file`.
/// Only direct regular files are touched; the directory itself and subdirectories stay.
CookCleanupResult cleanupCookCache(const std::string& directory,
                                   const std::vector<CookMeta>& keep);

} // namespace rona::core
