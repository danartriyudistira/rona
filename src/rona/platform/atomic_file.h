#pragma once

#include <filesystem>
#include <system_error>

namespace rona {

/// Replaces `target` with the already-written `temp` file. On POSIX this is an atomic
/// rename-over; on Windows it uses MoveFileExW(MOVEFILE_REPLACE_EXISTING) so a failed
/// replace never destroys the previous file (unlike remove-then-rename).
bool replaceFilePreservingOld(const std::filesystem::path& temp,
                              const std::filesystem::path& target,
                              std::error_code& ec);

} // namespace rona
