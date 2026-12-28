#pragma once

#include <string>
#include <vector>

namespace syntetika::media {

/// Batch Optimize Media targets. HAP variants stay on RONA's native texture-friendly
/// decode path; H.264 short-GOP targets the hardware video path (data["rona_hw_decode"]).
enum class OptimizePreset {
    Hap,
    HapAlpha,
    HapQ,
    H264_720p30,
    H264_1080p30,
    H264_720p60,
    H264_1080p60,
    Wav48k,
};

struct OptimizeOptions {
    std::string inputPath;
    std::string outputPath;
    OptimizePreset preset = OptimizePreset::Hap;
    int threads = 2;
    int crf = 20;
};

const char* optimizePresetId(OptimizePreset preset);
const char* optimizePresetLabel(OptimizePreset preset);
bool optimizePresetIsVideo(OptimizePreset preset);
bool optimizePresetUsesHardwareDecode(OptimizePreset preset);
std::string optimizeOutputExtension(OptimizePreset preset);

/// Builds the FFmpeg arguments (without executable) writing to a temporary output path.
std::vector<std::string> buildOptimizeFfmpegArgs(const OptimizeOptions& options,
                                                 const std::string& temporaryOutputPath);

} // namespace syntetika::media
