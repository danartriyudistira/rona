#pragma once

#include <string>

namespace rona::core {

/// Builds a standalone HTML document from the three CodePen-style parts.
///
/// `html` may be a full document (it contains `<html` or a doctype) or just a fragment.
/// A fragment is wrapped in a minimal document with a transparent, margin-free body; a
/// full document keeps its own head/body and receives the `<style>` and `<script>` blocks
/// at the right place. Used by the inline Website source, so it must stay dependency free
/// and testable.
///
/// `jsUrl` serves the JS from its own file instead of inlining it. A separate file is
/// preferred for the editor because browser errors then report the same line number the
/// user sees in the JS editor; inline code would be offset by the whole document. An empty
/// `jsUrl` inlines the script, which is what tests and standalone documents use.
std::string buildCodeDocument(const std::string& html, const std::string& css,
                              const std::string& js,
                              const std::string& jsUrl = std::string());

} // namespace rona::core
