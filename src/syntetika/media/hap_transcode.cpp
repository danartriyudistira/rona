#include "syntetika/media/hap_transcode.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace syntetika::media {
namespace {

std::string lowerExtension(const std::string& path) {
    const size_t sep = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (sep != std::string::npos && dot < sep))
        return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

bool hapFourcc(const unsigned char* type) {
    return std::memcmp(type, "Hap1", 4) == 0 || std::memcmp(type, "Hap5", 4) == 0 ||
           std::memcmp(type, "HapY", 4) == 0 || std::memcmp(type, "HapA", 4) == 0 ||
           std::memcmp(type, "HapM", 4) == 0;
}

uint64_t readBe(const unsigned char* data, int bytes) {
    uint64_t value = 0;
    for (int i = 0; i < bytes; ++i) value = (value << 8) | data[i];
    return value;
}

struct Atom {
    uint64_t end = 0;
    uint64_t payload = 0;
    char type[5] = {};
};

bool readAt(std::ifstream& stream, uint64_t offset, unsigned char* data, size_t size) {
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) return false;
    stream.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(size));
    return stream.gcount() == static_cast<std::streamsize>(size);
}

bool readAtom(std::ifstream& stream, uint64_t pos, uint64_t limit, Atom& atom) {
    if (pos > limit || limit - pos < 8) return false;
    unsigned char head[16] = {};
    if (!readAt(stream, pos, head, 8)) return false;
    uint64_t size = readBe(head, 4);
    std::memcpy(atom.type, head + 4, 4);
    atom.type[4] = '\0';
    uint64_t headerSize = 8;
    if (size == 1) {
        if (limit - pos < 16 || !readAt(stream, pos + 8, head + 8, 8)) return false;
        size = readBe(head + 8, 8);
        headerSize = 16;
    } else if (size == 0) {
        size = limit - pos;
    }
    if (size < headerSize || size > limit - pos) return false;
    atom.payload = pos + headerSize;
    atom.end = pos + size;
    return true;
}

bool stsdHasHap(std::ifstream& stream, const Atom& stsd) {
    if (stsd.end - stsd.payload < 8) return false;
    unsigned char header[8] = {};
    if (!readAt(stream, stsd.payload, header, 8)) return false;
    const uint64_t entryCount = readBe(header + 4, 4);
    uint64_t pos = stsd.payload + 8;
    for (uint64_t i = 0; i < entryCount && pos + 8 <= stsd.end; ++i) {
        unsigned char entry[8] = {};
        if (!readAt(stream, pos, entry, 8)) return false;
        const uint64_t entrySize = readBe(entry, 4);
        if (hapFourcc(entry + 4)) return true;
        if (entrySize < 8 || entrySize > stsd.end - pos) return false;
        pos += entrySize;
    }
    return false;
}

bool walkAtoms(std::ifstream& stream, uint64_t start, uint64_t end, int depth) {
    if (depth > 8) return false;
    uint64_t pos = start;
    while (pos + 8 <= end) {
        Atom atom;
        if (!readAtom(stream, pos, end, atom)) return false;
        if (std::strcmp(atom.type, "moov") == 0 || std::strcmp(atom.type, "trak") == 0 ||
            std::strcmp(atom.type, "mdia") == 0 || std::strcmp(atom.type, "minf") == 0 ||
            std::strcmp(atom.type, "stbl") == 0) {
            if (walkAtoms(stream, atom.payload, atom.end, depth + 1)) return true;
        } else if (std::strcmp(atom.type, "stsd") == 0) {
            if (stsdHasHap(stream, atom)) return true;
        }
        if (atom.end <= pos) return false;
        pos = atom.end;
    }
    return false;
}

} // namespace

bool isHapMovieFile(const std::string& path) {
    if (path.empty()) return false;
    // Paths in RONA are UTF-8 std::string values; decode as UTF-8 for Windows file APIs.
    std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
    if (!stream) return false;
    stream.seekg(0, std::ios::end);
    const std::streamoff length = stream.tellg();
    if (length <= 0) return false;
    return walkAtoms(stream, 0, static_cast<uint64_t>(length), 0);
}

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
    switch (preset) {
        case HapPreset::HapQ: return "HAP Q";
        case HapPreset::HapAlpha: return "HAP Alpha";
        case HapPreset::Hap:
        default: return "HAP";
    }
}

std::string hapPresetFormat(HapPreset preset) {
    switch (preset) {
        case HapPreset::HapQ: return "hap_q";
        case HapPreset::HapAlpha: return "hap_alpha";
        case HapPreset::Hap:
        default: return "hap";
    }
}

int alignHapDimension(int value) {
    const int clamped = std::clamp(value, 16, 4096);
    return (clamped / 4) * 4;
}

namespace {

std::string formatFps(double fps) {
    double value = fps;
    if (!(value > 0.0) || value > 240.0) value = 60.0;
    value = std::clamp(value, 1.0, 240.0);
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    std::string text(buffer);
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    return text.empty() ? "60" : text;
}

} // namespace

std::string makeHapOutputPath(const std::string& inputPath, HapPreset preset) {
    if (inputPath.empty()) return {};
    // Split on bytes rather than std::filesystem so UTF-8 file names survive intact and
    // forward slashes stay consistent across Windows and tests.
    const size_t sep = inputPath.find_last_of("/\\");
    const std::string dir = sep == std::string::npos ? std::string() : inputPath.substr(0, sep + 1);
    const std::string name =
        sep == std::string::npos ? inputPath : inputPath.substr(sep + 1);
    const size_t dot = name.find_last_of('.');
    const std::string stem = dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
    const std::string suffix = preset == HapPreset::HapQ      ? "_hapq"
                               : preset == HapPreset::HapAlpha ? "_hap_alpha"
                                                               : "_hap";
    return dir + stem + suffix + ".mov";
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

std::vector<std::string> buildRawHapFfmpegArgs(const RawHapEncodeOptions& options,
                                               const std::string& temporaryOutputPath) {
    const int width = alignHapDimension(options.width);
    const int height = alignHapDimension(options.height);
    const int threads = std::clamp(options.threads, 1, 16);
    std::vector<std::string> args = {
        "-hide_banner",
        "-loglevel",
        "error",
        "-nostdin",
        "-y",
        "-f",
        "rawvideo",
        "-pix_fmt",
        "rgba",
        "-s",
        std::to_string(width) + "x" + std::to_string(height),
        "-r",
        formatFps(options.fps),
        "-i",
        "pipe:0",
        "-an",
        "-c:v",
        "hap",
        "-format",
        hapPresetFormat(options.preset),
        "-compressor",
        "snappy",
        "-pix_fmt",
        "rgba",
        "-threads",
        std::to_string(threads),
        "-movflags",
        "+faststart",
        "-f",
        "mov",
        temporaryOutputPath,
    };
    return args;
}

} // namespace syntetika::media
