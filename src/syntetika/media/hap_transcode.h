#pragma once

#include <string>
#include <vector>

namespace syntetika::media {

/// HAP still-frame variants supported by the Convert to HAP action.
enum class HapPreset {
    HapQ = 0, ///< DXT5-YCoCg, higher quality (recommended)
    Hap = 1,  ///< DXT1, smaller/faster
};

/// Inputs for an offline HAP transcode. Paths are filesystem paths; the command builder is
/// headless so it can be unit-tested without Qt/FFmpeg process code.
struct HapTranscodeOptions {
    std::string inputPath;
    std::string outputPath;
    HapPreset preset = HapPreset::HapQ;
    int maxWidth = 1920;
    int maxHeight = 1080;
    int audioBitrateKbps = 256;
    int threads = 2;
};

/// Reports a filesystem path list ending in `.mov` etc. for video media clip eligibility.
bool isHapVideoPath(const std::string& path);

/// Inspects a QuickTime/MP4 movie's sample descriptions (`moov/trak/mdia/minf/stbl/stsd`)
/// for HAP fourccs (`Hap1`, `Hap5`, `HapY`, `HapA`, `HapM`). Walks atom headers only, so
/// files with `moov` at the start or the end are both detected.
bool isHapMovieFile(const std::string& path);

/// Display/CLI-safe name of the preset ("HAP Q" / "HAP").
std::string hapPresetName(HapPreset preset);

/// FFmpeg `-format` value for the HAP encoder ("hap_q" / "hap").
std::string hapPresetFormat(HapPreset preset);

/// Default output path next to the input: `<stem>_hapq.mov` or `<stem>_hap.mov`.
std::string makeHapOutputPath(const std::string& inputPath, HapPreset preset);

/// Builds the FFmpeg argument list (excluding the executable path) for converting the
/// source to MOV + HAP. Output is written to `temporaryOutputPath` first so the caller can
/// atomically rename it after a successful process exit.
std::vector<std::string> buildHapFfmpegArgs(const HapTranscodeOptions& options,
                                            const std::string& temporaryOutputPath);

} // namespace syntetika::media
