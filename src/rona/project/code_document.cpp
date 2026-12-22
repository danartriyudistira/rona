#include "rona/project/code_document.h"

#include <algorithm>
#include <cctype>

namespace rona::core {
namespace {

std::string lowered(const std::string& text) {
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// Case-insensitive search for the first occurrence of `needle` in `haystack` (already
/// lowercased). Returns npos when absent.
size_t findLower(const std::string& haystackLower, const char* needle) {
    const std::string target = lowered(needle);
    const size_t at = haystackLower.find(target);
    return at;
}

std::string insertBefore(const std::string& document, size_t at, const std::string& block) {
    if (at == std::string::npos || at > document.size()) return document + block;
    return document.substr(0, at) + block + document.substr(at);
}

/// A page that echoes `</script>` inside a string would end its own script block.
std::string guardScript(const std::string& js) {
    std::string out;
    out.reserve(js.size());
    const std::string lower = lowered(js);
    for (size_t i = 0; i < js.size(); ++i) {
        if (lower.compare(i, 8, "</script") == 0) {
            out += "<\\/script";
            i += 7;
            continue;
        }
        out += js[i];
    }
    return out;
}

bool looksLikeDocument(const std::string& html) {
    const std::string lower = lowered(html);
    return lower.find("<!doctype") != std::string::npos ||
           lower.find("<html") != std::string::npos;
}

} // namespace

std::string buildCodeDocument(const std::string& html, const std::string& css,
                              const std::string& js, const std::string& jsUrl) {
    const std::string style = css.empty() ? std::string() : "<style>\n" + css + "\n</style>\n";
    std::string script;
    if (!js.empty()) {
        // A separate file keeps line numbers identical to the JS editor. Inline JS is only
        // used when no URL is given (documents built outside the browser source).
        script = jsUrl.empty() ? "<script>\n" + guardScript(js) + "\n</script>\n"
                               : "<script src=\"" + jsUrl + "\"></script>\n";
    }

    if (!looksLikeDocument(html)) {
        std::string document = "<!doctype html>\n<html>\n<head>\n";
        document += "<meta charset=\"utf-8\">\n";
        document += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
        document += "<style>html,body{margin:0;height:100%;background:transparent;"
                    "overflow:hidden}</style>\n";
        document += style;
        document += "</head>\n<body>\n";
        document += html;
        document += "\n";
        document += script;
        document += "</body>\n</html>\n";
        return document;
    }

    std::string document = html;
    const std::string lower = lowered(document);
    size_t head = findLower(lower, "</head>");
    if (head != std::string::npos) {
        document = insertBefore(document, head, style);
    } else {
        const size_t body = findLower(lower, "<body");
        document = body != std::string::npos ? insertBefore(document, body, style)
                                             : style + document;
    }
    const std::string lower2 = lowered(document);
    const size_t bodyEnd = findLower(lower2, "</body>");
    document = bodyEnd != std::string::npos ? insertBefore(document, bodyEnd, script)
                                            : document + "\n" + script;
    return document;
}

} // namespace rona::core
