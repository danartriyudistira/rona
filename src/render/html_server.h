#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rona::render::html {

/// A tiny HTTP server on 127.0.0.1 that serves the HTML file of a browser clip and injects
/// a three-line script into it. That script is the only way Rona can talk to a page: the
/// obs-browser source has no JavaScript API, and changing its `url` or `css` destroys and
/// recreates the browser (a reload), so values cannot be pushed through settings.
///
/// Call `start()` once from the UI thread. Everything else is thread-safe: sources are
/// created on the render thread and ask for their served URL there.
void start();
void stop();

/// True once the listener is up; `serve` returns an empty string before that.
bool running();
int port();

/// Serves `localFile` (an absolute path) at a URL owned by `clipId`, remembering the file's
/// directory as the root for its relative resources. Returns the URL, or an empty string
/// when the server is not running or the file is not a local path.
std::string serve(uint64_t clipId, const std::string& localFile);

/// Registers an inline CodePen-style page for a clip (HTML/CSS/JS kept in the project, no
/// files on disk) and returns its URL. `version` goes into the query so an edit reloads
/// the browser source instead of showing the previous document.
std::string serveCode(uint64_t clipId, const std::string& token, const std::string& html,
                      const std::string& css, const std::string& js, uint64_t version);

/// Console lines posted by an inline page, oldest first.
std::vector<std::string> logs(uint64_t clipId);
void clearLogs(uint64_t clipId);

/// Absolute local path behind a clip's served URL, or an empty string when it is not served.
std::string localFile(uint64_t clipId);

void forget(uint64_t clipId);

/// Scroll position of a served page, 0..1. Pushed to every page connected for that clip; a
/// newly connected page immediately receives the current value.
void setScroll(uint64_t clipId, double fraction);
/// Scrolls a served page by `pixels` (positive scrolls down/right), for interactive wheel input
/// on pages whose own CSS may disable native document scrolling.
void scrollBy(uint64_t clipId, double pixels);
double scroll(uint64_t clipId);

/// True when the clip's page is served by us, so it can receive `setScroll`.
bool serves(uint64_t clipId);

} // namespace rona::render::html
