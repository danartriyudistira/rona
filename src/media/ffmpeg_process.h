#pragma once

// POSIX helpers for locating and running the ffmpeg CLI (proxy builder + audio PCM
// decode cache). Windows keeps its CreateProcessW implementation in the .cpp files.

#if !defined(_WIN32)

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "rona/domain/exe_path.h"

namespace rona::media {

/// Locates the ffmpeg executable: RONA_FFMPEG override, a copy named `ffmpeg` next to
/// the Rona executable (or in the bundle Resources folder), then `ffmpeg` on PATH.
inline std::string findFfmpeg() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (const char* env = std::getenv("RONA_FFMPEG"); env && *env) return env;

    std::vector<fs::path> candidates;
    const fs::path exe = executableDir();
    candidates.push_back(exe / "ffmpeg");
    candidates.push_back(exe.parent_path() / "Resources" / "ffmpeg");
    candidates.push_back(exe.parent_path() / "ffmpeg");
    candidates.push_back(exe.parent_path().parent_path() / "ffmpeg");
    candidates.push_back(exe.parent_path().parent_path().parent_path() / "ffmpeg");
    if (const char* pathEnv = std::getenv("PATH")) {
        std::string paths(pathEnv);
        size_t start = 0;
        while (start <= paths.size()) {
            const size_t end = paths.find(':', start);
            const std::string dir =
                paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!dir.empty()) candidates.push_back(fs::path(dir) / "ffmpeg");
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    for (const fs::path& candidate : candidates) {
        if (::access(candidate.c_str(), X_OK) == 0) return candidate.string();
    }
    return {};
}

/// Runs argv[0] with argv without a shell, waits for completion, returns the exit code
/// (or -1 on spawn failure). Background work runs at low priority so transcoding never
/// starves the audio mixer or compositor.
inline int runProcess(const std::vector<std::string>& args, bool lowPriority) {
    if (args.empty()) return -1;
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (lowPriority) ::setpriority(PRIO_PROCESS, 0, 10);
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) ::close(devnull);
        }
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace rona::media

#endif
