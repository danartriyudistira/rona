#include "media/proxy.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include "media/ffmpeg_process.h"
#endif

#include <algorithm>
#include <cstdio>
#include <deque>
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

struct ProxyJob {
    std::string source;
    std::string output;
    std::string key;
};

std::mutex g_mutex;
/// Every clip waiting on a file's proxy build. Two clips can share the same media file,
/// so one build must notify all of them when it finishes.
std::unordered_map<std::string, std::vector<std::pair<uint64_t, ProxyCallback>>> g_waiters;
std::deque<ProxyJob> g_jobQueue;
int g_activeWorkers = 0;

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
    fs::path exe(module);
    fs::path candidate = exe.parent_path() / "ffmpeg.exe";
    std::error_code ec;
    if (fs::exists(candidate, ec)) return candidate.string();
    return {};
}

bool runFfmpeg(const std::string& ffmpeg, const std::string& source,
               const std::string& output) {
    // Cap x264 to 2 threads and run at BELOW_NORMAL_PRIORITY_CLASS so background proxy
    // transcoding never starves the 48 kHz audio mixer or 60 fps D3D11 compositor on 4-core laptops.
    std::wstring command = L"\"" + widen(ffmpeg) + L"\" -y -nostdin -hide_banner -loglevel error " +
                           L"-threads 2 -i \"" + widen(source) + L"\" " +
                           L"-c:v libx264 -preset ultrafast -threads 2 -crf 20 " +
                           L"-force_key_frames \"expr:gte(t,n_forced*0.25)\" " +
                           L"-sc_threshold 0 " +
                           L"-c:a aac -b:a 192k -ac 2 " +
                           L"-movflags +faststart " +
                           L"\"" + widen(output) + L"\"";

    // CREATE_NO_WINDOW only: BELOW_NORMAL_PRIORITY_CLASS can stall ffmpeg completely under
    // Windows power throttling (EcoQoS), leaving proxy builds stuck at zero bytes.
    // CPU contention stays bounded via the explicit 2-thread cap below.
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
#else
std::string ffmpegPath() { return findFfmpeg(); }

bool runFfmpeg(const std::string& ffmpeg, const std::string& source,
               const std::string& output) {
    return runProcess({ffmpeg, "-y", "-nostdin", "-hide_banner", "-loglevel", "error",
                       "-threads", "2", "-i", source, "-c:v", "libx264", "-preset",
                       "ultrafast", "-threads", "2", "-crf", "20", "-force_key_frames",
                       "expr:gte(t,n_forced*0.25)", "-sc_threshold", "0", "-c:a", "aac",
                       "-b:a", "192k", "-ac", "2", "-movflags", "+faststart", output},
                      true) == 0;
}
#endif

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
    bool spawnWorker = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto& waiters = g_waiters[key];
        const bool building = !waiters.empty();
        waiters.emplace_back(clipId, callback);
        if (building) return; // an existing build will notify this waiter too
        g_jobQueue.push_back(ProxyJob{source, output, key});
        // Limit concurrent ffmpeg processes (1 on <=8-thread laptops, max 2 on desktop workstations)
        const unsigned hw = std::thread::hardware_concurrency();
        const int maxWorkers = (hw >= 16) ? 2 : 1;
        if (g_activeWorkers < maxWorkers) {
            ++g_activeWorkers;
            spawnWorker = true;
        }
    }

    if (!spawnWorker) return;

    std::thread([] {
        const std::string ffmpeg = ffmpegPath();
        for (;;) {
            ProxyJob job;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (g_jobQueue.empty()) {
                    --g_activeWorkers;
                    return;
                }
                job = std::move(g_jobQueue.front());
                g_jobQueue.pop_front();
            }

            bool ok = false;
            if (!ffmpeg.empty()) {
                const std::string temporary = job.output + ".part.mp4";
                ok = runFfmpeg(ffmpeg, job.source, temporary);
                std::error_code ec;
                if (ok) {
                    fs::remove(job.output, ec);
                    fs::rename(temporary, job.output, ec);
                    ok = !ec;
                }
                if (!ok) fs::remove(temporary, ec);
            }
            std::vector<std::pair<uint64_t, ProxyCallback>> waiters;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                const auto found = g_waiters.find(job.key);
                if (found != g_waiters.end()) {
                    waiters = std::move(found->second);
                    g_waiters.erase(found);
                }
            }
            for (auto& waiter : waiters) {
                if (waiter.second)
                    waiter.second(waiter.first, ok ? job.output : std::string());
            }
        }
    }).detach();
}

} // namespace rona::media
