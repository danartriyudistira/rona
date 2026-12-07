#include "media/proxy.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rona::media {
namespace {

namespace fs = std::filesystem;

using ProxyCallback = std::function<void(uint64_t, std::string)>;

std::mutex g_mutex;
/// Every clip waiting on a file's proxy build. Two clips can share the same media file,
/// so one build must notify all of them when it finishes.
std::unordered_map<std::string, std::vector<std::pair<uint64_t, ProxyCallback>>> g_waiters;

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
    fs::path exe(module);
    fs::path candidate = exe.parent_path() / "ffmpeg.exe";
    std::error_code ec;
    if (fs::exists(candidate, ec)) return candidate.string();
    return {};
}

std::string makeKey(const std::string& source) {
    std::error_code ec;
    const fs::path path(source);
    const auto size = fs::file_size(path, ec);
    const auto stamp = fs::last_write_time(path, ec);
    const auto ticks = stamp.time_since_epoch().count();
    // Version tag: bump when the proxy recipe changes so stale cache files are rebuilt.
    return source + "|" + std::to_string(static_cast<long long>(size)) + "|" +
           std::to_string(static_cast<long long>(ticks)) + "|p2audio";
}

bool runFfmpeg(const std::string& ffmpeg, const std::string& source,
               const std::string& output) {
    std::wstring command = L"\"" + widen(ffmpeg) + L"\" -y -hide_banner -loglevel error " +
                           L"-i \"" + widen(source) + L"\" " +
                           L"-c:v libx264 -preset ultrafast -crf 20 " +
                           L"-force_key_frames \"expr:gte(t,n_forced*0.25)\" " +
                           L"-sc_threshold 0 " +
                           L"-c:a aac -b:a 192k -ac 2 " +
                           L"-movflags +faststart " +
                           L"\"" + widen(output) + L"\"";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring mutableCommand = command;
    if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exitCode == 0;
}

} // namespace

std::string proxyPathFor(const std::string& source, const std::string& cacheDir) {
    fs::path proxies = fs::path(cacheDir) / "Proxies";
    const std::string key = hex(fnv1a(makeKey(source)));
    return (proxies / (key + ".mp4")).string();
}

void ensureProxy(uint64_t clipId, const std::string& source, const std::string& cacheDir,
                 std::function<void(uint64_t, std::string)> callback) {
    if (source.empty()) {
        if (callback) callback(clipId, {});
        return;
    }

    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) {
        if (callback) callback(clipId, {});
        return;
    }

    const fs::path cachePath = fs::path(cacheDir) / "Proxies";
    fs::create_directories(cachePath, ec);
    const std::string output = proxyPathFor(source, cacheDir);

    if (fs::is_regular_file(output, ec) && fs::file_size(output, ec) > 1024) {
        if (callback) callback(clipId, output);
        return;
    }

    const std::string key = makeKey(source);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto& waiters = g_waiters[key];
        const bool building = !waiters.empty();
        waiters.emplace_back(clipId, callback);
        if (building) return; // an existing build will notify this waiter too
    }

    std::thread([source, output, key] {
        const std::string ffmpeg = ffmpegPath();
        bool ok = false;
        if (!ffmpeg.empty()) {
            const std::string temporary = output + ".part.mp4";
            ok = runFfmpeg(ffmpeg, source, temporary);
            std::error_code ec;
            if (ok) {
                fs::remove(output, ec);
                fs::rename(temporary, output, ec);
                ok = !ec;
            }
            if (!ok) fs::remove(temporary, ec);
        }
        std::vector<std::pair<uint64_t, ProxyCallback>> waiters;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const auto found = g_waiters.find(key);
            if (found != g_waiters.end()) {
                waiters = std::move(found->second);
                g_waiters.erase(found);
            }
        }
        for (auto& waiter : waiters) {
            if (waiter.second)
                waiter.second(waiter.first, ok ? output : std::string());
        }
    }).detach();
}

} // namespace rona::media
