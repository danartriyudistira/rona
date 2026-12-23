#pragma once

// Locating the running executable and the resource folders that ship next to it
// (assets/, shaders/). Windows keeps everything beside rona.exe; macOS may run
// either from the build tree (build/bin/64bit/rona) or from Rona.app/Contents/MacOS
// with resources under Contents/Resources.

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#else
#include <climits>
#include <unistd.h>
#endif

namespace rona {

inline std::filesystem::path executablePath() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return {};
    return std::filesystem::path(buf);
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    std::error_code ec;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(buf.data(), ec);
    return ec ? std::filesystem::path(buf.data()) : resolved;
#else
    char buf[PATH_MAX]{};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    return std::filesystem::path(std::string(buf, static_cast<size_t>(n)));
#endif
}

inline std::filesystem::path executableDir() {
    const std::filesystem::path exe = executablePath();
    return exe.empty() ? std::filesystem::path(".") : exe.parent_path();
}

/// Absolute path of a top-level resource folder ("assets", "shaders"). Probes the
/// executable directory, the macOS bundle Resources folder, a few parent folders
/// (build/bin/64bit -> project root), and the current working directory.
inline std::string resourceDir(const char* name) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path exe = executableDir();
    std::vector<fs::path> candidates;
    candidates.push_back(exe / name);
    candidates.push_back(exe.parent_path() / "Resources" / name);
    candidates.push_back(exe.parent_path() / name);
    candidates.push_back(exe.parent_path().parent_path() / name);
    candidates.push_back(exe.parent_path().parent_path().parent_path() / name);
    const fs::path cwd = fs::current_path(ec);
    if (!ec) {
        candidates.push_back(cwd / name);
        candidates.push_back(cwd.parent_path() / name);
        candidates.push_back(cwd.parent_path().parent_path() / name);
    }
    for (const fs::path& candidate : candidates) {
        if (fs::exists(candidate, ec)) return candidate.generic_string();
    }
    return (exe / name).generic_string();
}

inline std::string executableDirString() {
    return executableDir().generic_string();
}

} // namespace rona
