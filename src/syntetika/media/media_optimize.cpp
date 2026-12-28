#include "syntetika/media/media_optimize.h"

#include <algorithm>
#include <string>

namespace syntetika::media {
namespace {

struct H264Target {
    int width = 1280;
    int height = 720;
    int fps = 30;
};

H264Target h264Target(OptimizePreset preset) {
    switch (preset) {
    case OptimizePreset::H264_720p30: return {1280, 720, 30};
    case OptimizePreset::H264_1080p30: return {1920, 1080, 30};
    case OptimizePreset::H264_720p60: return {1280, 720, 60};
    case OptimizePreset::H264_1080p60: return {1920, 1080, 60};
    default: return {1280, 720, 30};
    }
}

} // namespace

const char* optimizePresetId(OptimizePreset preset) {
    switch (preset) {
    case OptimizePreset::Hap: return "hap";
    case OptimizePreset::HapAlpha: return "hap_alpha";
    case OptimizePreset::HapQ: return "hap_q";
    case OptimizePreset::H264_720p30: return "h264_720p30";
    case OptimizePreset::H264_1080p30: return "h264_1080p30";
    case OptimizePreset::H264_720p60: return "h264_720p60";
    case OptimizePreset::H264_1080p60: return "h264_1080p60";
    case OptimizePreset::Wav48k: return "wav48k";
    }
    return "hap";
}

const char* optimizePresetLabel(OptimizePreset preset) {
    switch (preset) {
    case OptimizePreset::Hap: return "HAP (DXT1, no alpha)";
    case OptimizePreset::HapAlpha: return "HAP Alpha (DXT5, alpha)";
    case OptimizePreset::HapQ: return "HAP Q (DXT5-YCoCg, high quality)";
    case OptimizePreset::H264_720p30: return "H.264 Hardware 720p 30fps (short GOP)";
    case OptimizePreset::H264_1080p30: return "H.264 Hardware 1080p 30fps (short GOP)";
    case OptimizePreset::H264_720p60: return "H.264 Hardware 720p 60fps (short GOP)";
    case OptimizePreset::H264_1080p60: return "H.264 Hardware 1080p 60fps (short GOP)";
    case OptimizePreset::Wav48k: return "WAV 48 kHz stereo PCM";
    }
    return "HAP";
}

bool optimizePresetIsVideo(OptimizePreset preset) {
    return preset != OptimizePreset::Wav48k;
}

bool optimizePresetUsesHardwareDecode(OptimizePreset preset) {
    return preset == OptimizePreset::H264_720p30 || preset == OptimizePreset::H264_1080p30 ||
           preset == OptimizePreset::H264_720p60 || preset == OptimizePreset::H264_1080p60;
}

std::string optimizeOutputExtension(OptimizePreset preset) {
    if (preset == OptimizePreset::Wav48k) return ".wav";
    if (optimizePresetUsesHardwareDecode(preset)) return ".mp4";
    return ".mov";
}

std::vector<std::string> buildOptimizeFfmpegArgs(const OptimizeOptions& options,
                                                 const std::string& temporaryOutputPath) {
    const int threads = std::clamp(options.threads, 1, 16);
    std::vector<std::string> args = {
        "-hide_banner", "-loglevel", "error", "-nostdin", "-y",
        "-progress", "pipe:1", "-nostats", "-i", options.inputPath,
    };

    if (options.preset == OptimizePreset::Wav48k) {
        args.insert(args.end(), {"-vn", "-ac", "2", "-ar", "48000", "-c:a", "pcm_s16le",
                                 "-f", "wav", temporaryOutputPath});
        return args;
    }

    if (optimizePresetUsesHardwareDecode(options.preset)) {
        const H264Target target = h264Target(options.preset);
        const int gop = target.fps >= 60 ? 30 : 15; // keyframe every 0.5 s
        const int crf = std::clamp(options.crf, 12, 35);
        const std::string filter =
            "scale=w='min(" + std::to_string(target.width) + ",iw)':h='min(" +
            std::to_string(target.height) + ",ih)':force_original_aspect_ratio=decrease:flags=lanczos," +
            "scale=trunc(iw/2)*2:trunc(ih/2)*2,fps=" + std::to_string(target.fps) +
            ",format=yuv420p";
        args.insert(args.end(),
                    {"-an", "-vf", filter, "-c:v", "libx264", "-preset", "veryfast", "-crf",
                     std::to_string(crf), "-profile:v", "high", "-pix_fmt", "yuv420p", "-g",
                     std::to_string(gop), "-keyint_min", std::to_string(gop), "-sc_threshold",
                     "0", "-threads", std::to_string(threads), "-movflags", "+faststart", "-f",
                     "mp4", temporaryOutputPath});
        return args;
    }

    std::string format = "hap";
    if (options.preset == OptimizePreset::HapAlpha) format = "hap_alpha";
    else if (options.preset == OptimizePreset::HapQ) format = "hap_q";
    args.insert(args.end(),
                {"-an", "-vf", "format=rgba", "-c:v", "hap", "-format", format, "-compressor",
                 "snappy", "-pix_fmt", "rgba", "-threads", std::to_string(threads), "-movflags",
                 "+faststart", "-f", "mov", temporaryOutputPath});
    return args;
}

} // namespace syntetika::media
