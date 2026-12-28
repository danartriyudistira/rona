#include "rona/platform/atomic_file.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#endif

namespace rona {

bool replaceFilePreservingOld(const std::filesystem::path& temp,
                              const std::filesystem::path& target,
                              std::error_code& ec) {
    ec.clear();
#if defined(_WIN32)
    const std::wstring from = temp.wstring();
    const std::wstring to = target.wstring();
    if (MoveFileExW(from.c_str(), to.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
#else
    std::filesystem::rename(temp, target, ec);
    return !ec;
#endif
}

} // namespace rona
