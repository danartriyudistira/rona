#include "media/audio_pcm.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "media/ffmpeg_process.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace rona::media {
namespace {

namespace fs = std::filesystem;

uint64_t fnv1a(const std::string& text) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hex(uint64_t value) {
    char buffer[17]{};
    std::snprintf(buffer, sizeof(buffer), "%016llx",
                  static_cast<unsigned long long>(value));
    return buffer;
}

std::string cacheKey(const std::string& mediaPath) {
    std::error_code ec;
    const fs::path path(mediaPath);
    const auto size = fs::file_size(path, ec);
    const auto stamp = fs::last_write_time(path, ec);
    // Bump the tag when the decode recipe changes so stale caches are rebuilt.
    return mediaPath + "|" + std::to_string(static_cast<long long>(size)) + "|" +
           std::to_string(static_cast<long long>(stamp.time_since_epoch().count())) +
           "|af32v1";
}

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), size);
    if (!wide.empty() && wide.back() == L'\0') wide.pop_back();
    return wide;
}

std::string ffmpegPath() {
    wchar_t module[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, MAX_PATH);
    if (length == 0) return {};
    std::error_code ec;
    const fs::path candidate = fs::path(module).parent_path() / "ffmpeg.exe";
    if (fs::exists(candidate, ec)) return candidate.string();
    return {};
}

bool runFfmpeg(const std::string& ffmpeg, const std::string& source,
               const std::string& output) {
    std::wstring command = L"\"" + widen(ffmpeg) + L"\" -y -nostdin -hide_banner " +
                           L"-threads 2 -loglevel error -i \"" + widen(source) + L"\" " +
                           L"-vn -ac 2 -ar 48000 -f f32le \"" + widen(output) + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // CREATE_NO_WINDOW only: BELOW_NORMAL_PRIORITY_CLASS makes ffmpeg (notably on recent
    // Windows power-throttled laptops) stall with almost no CPU, leaving decode/proxy stuck.
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process))
        return false;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exitCode == 0;
}
#else
std::string ffmpegPath() { return findFfmpeg(); }

bool runFfmpeg(const std::string& ffmpeg, const std::string& source,
               const std::string& output) {
    return runProcess({ffmpeg, "-y", "-nostdin", "-hide_banner", "-threads", "2",
                       "-loglevel", "error", "-i", source, "-vn", "-ac", "2", "-ar",
                       "48000", "-f", "f32le", output},
                      true) == 0;
}
#endif

} // namespace

std::string audioCachePathFor(const std::string& mediaPath, const std::string& cacheDir) {
    if (mediaPath.empty() || cacheDir.empty()) return {};
    const fs::path audio = fs::path(cacheDir) / "Audio";
    return (audio / (hex(fnv1a(cacheKey(mediaPath))) + ".f32")).string();
}

PcmClip::~PcmClip() {
#if defined(_WIN32)
    if (data_) UnmapViewOfFile(data_);
    if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
#else
    if (data_) munmap(const_cast<float*>(data_), static_cast<size_t>(mappedBytes_));
    if (fd_ >= 0) close(fd_);
#endif
}

std::shared_ptr<const PcmClip> PcmClip::open(const std::string& path) {
    if (path.empty()) return nullptr;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size < sizeof(float) * kChannels) return nullptr;

    auto clip = std::shared_ptr<PcmClip>(new PcmClip());
    const int64_t frames =
        static_cast<int64_t>(size / (sizeof(float) * static_cast<size_t>(kChannels)));
    if (frames <= 0) return nullptr;

#if defined(_WIN32)
    const HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (!mapping) return nullptr;
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(mapping);
        return nullptr;
    }
    clip->mapping_ = mapping;
    clip->data_ = static_cast<const float*>(view);
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return nullptr;
    void* view = mmap(nullptr, static_cast<size_t>(size), PROT_READ, MAP_PRIVATE, fd, 0);
    if (view == MAP_FAILED) {
        close(fd);
        return nullptr;
    }
    clip->fd_ = fd;
    clip->data_ = static_cast<const float*>(view);
#endif

    clip->frames_ = frames;
    clip->mappedBytes_ = static_cast<int64_t>(size);
    return clip;
}

void PcmClip::read(int channel, int64_t startFrame, int count, float* out) const {
    if (!out || count <= 0) return;
    std::fill(out, out + count, 0.0f);
    if (data_ == nullptr) return;

    const int64_t begin = std::max<int64_t>(startFrame, 0);
    const int64_t end = std::min<int64_t>(startFrame + count, frames_);
    if (end <= begin) return;

    const int ch = std::clamp(channel, 0, kChannels - 1);
    const float* src = data_ + begin * kChannels + ch;
    float* dst = out + (begin - startFrame);
    for (int64_t i = begin; i < end; ++i) {
        *dst++ = *src;
        src += kChannels;
    }
}

std::string decodeAudioCache(const std::string& mediaPath, const std::string& cacheDir,
                             std::string* reason) {
    const auto fail = [reason](const char* why) {
        if (reason) *reason = why;
        return std::string();
    };
    if (mediaPath.empty() || cacheDir.empty()) return fail("no path");
    std::error_code ec;
    if (!fs::is_regular_file(mediaPath, ec)) return fail("media file missing");

    const std::string output = audioCachePathFor(mediaPath, cacheDir);
    if (output.empty()) return fail("no cache path");
    if (fs::is_regular_file(output, ec) && fs::file_size(output, ec) > 1024) {
        if (reason) reason->clear();
        return output;
    }

    fs::create_directories(fs::path(output).parent_path(), ec);
    const std::string ffmpeg = ffmpegPath();
    if (ffmpeg.empty()) return fail("ffmpeg not found (install ffmpeg or set RONA_FFMPEG)");

    const std::string temporary = output + ".part";
    fs::remove(temporary, ec);
    if (!runFfmpeg(ffmpeg, mediaPath, temporary)) {
        fs::remove(temporary, ec);
        return fail("ffmpeg decode failed");
    }
    if (!fs::is_regular_file(temporary, ec) || fs::file_size(temporary, ec) < 1024) {
        fs::remove(temporary, ec);
        return fail("no audio track");
    }
    fs::remove(output, ec);
    fs::rename(temporary, output, ec);
    if (ec) return fail("could not move the cache into place");
    if (reason) reason->clear();
    return output;
}

} // namespace rona::media
