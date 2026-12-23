#include "syntetika/media/hap_transcode.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace syntetika::media {
namespace {

std::string lowerExtension(const std::string& path) {
    const std::filesystem::path p(path);
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

} // namespace

bool isHapVideoPath(const std::string& path) {
    if (path.empty()) return false;
    const std::string ext = lowerExtension(path);
    static const char* const kVideoExts[] = {
        ".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi", ".mxf", ".mts",
        ".m2ts", ".ts", ".mpg", ".mpeg", ".wmv", ".flv", ".3gp", ".ogv"};
    for (const char* candidate : kVideoExts)
        if (ext == candidate) return true;
    return false;
}

std::string hapPresetName(HapPreset preset) {
    return preset == HapPreset::HapQ ? "HAP Q" : "HAP";
}

std::string hapPresetFormat(HapPreset preset) {
    return preset == HapPreset::HapQ ? "hap_q" : "hap";
}

std::string makeHapOutputPath(const std::string& inputPath, HapPreset preset) {
    if (inputPath.empty()) return {};
    const std::filesystem::path input(inputPath);
    const std::filesystem::path dir = input.parent_path();
    const std::string stem = input.stem().string();
    const std::string suffix = preset == HapPreset::HapQ ? "_hapq" : "_hap";
    const std::filesystem::path outName = stem + suffix + ".mov";
    return (dir.empty() ? outName : dir / outName).generic_string();
}

std::vector<std::string> buildHapFfmpegArgs(const HapTranscodeOptions& options,
                                            const std::string& temporaryOutputPath) {
    const int maxW = std::max(16, options.maxWidth);
    const int maxH = std::max(16, options.maxHeight);
    const int audioKbps = std::clamp(options.audioBitrateKbps, 64, 512);
    const int threads = std::clamp(options.threads, 1, 16);
    const std::string filter =
        "scale=w='min(" + std::to_string(maxW) + ",iw)':h='min(" + std::to_string(maxH) +
        ",ih)':force_original_aspect_ratio=decrease:flags=lanczos," 
        "scale=trunc(iw/4)*4:trunc(ih/4)*4,format=rgba";
    std::vector<std::string> args = {
        "-hide_banner",
        "-loglevel", "error",
        "-nostdin",
        "-y",
        "-progress", "pipe:1",
        "-nostats",
        "-i", options.inputPath,
        "-vf", filter,
        "-c:v", "hap",
        "-format", hapPresetFormat(options.preset),
        "-compressor", "snappy",
        "-pix_fmt", "rgba",
        "-threads", std::to_string(threads),
        "-c:a", "aac",
        "-b:a", std::to_string(audioKbps) + "k",
        "-ar", "48000",
        "-ac", "2",
        "-movflags", "+faststart",
        "-f", "mov",
        temporaryOutputPath,
    };
    return args;
}

} // namespace syntetika::media
