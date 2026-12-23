#include "rona/engine/html_server.h"

#include "rona/project/code_document.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <deque>
#include <cstdio>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace rona::render::html {
namespace {

constexpr int kMaxRequest = 8192;

struct Entry {
    uint64_t clipId = 0;
    std::string file;  ///< absolute path of the page
    std::string root;  ///< directory that relative resources resolve against
    std::string token; ///< random id, so only pages we loaded can fetch their resources
};

struct CodePage {
    uint64_t clipId = 0;
    std::string document;
    std::string js; ///< served at `<page>/script.js` so errors keep editor line numbers
};

std::mutex g_mutex;
std::unordered_map<uint64_t, Entry> g_entries;
std::unordered_map<uint64_t, double> g_scroll;
/// Inline pages keyed by token, plus the console lines their pages posted back.
std::unordered_map<std::string, CodePage> g_code;
std::unordered_map<uint64_t, std::deque<std::string>> g_logs;

/// Sockets waiting for scroll values. Touched only on the thread that owns the server.
struct Subscriber {
    QTcpSocket* socket = nullptr;
    uint64_t clipId = 0;
};
std::vector<Subscriber> g_subscribers;

/// Page that was served last: absolute-path requests that arrive without a Referer fall
/// back to it, so a page using src="/assets/x.png" still finds its files.
std::string g_lastToken;

QTcpServer* g_server = nullptr;
int g_port = 0;

QByteArray mimeFor(const QString& suffix) {
    static const std::pair<const char*, const char*> kTable[] = {
        {"html", "text/html; charset=utf-8"},  {"htm", "text/html; charset=utf-8"},
        {"css", "text/css; charset=utf-8"},    {"js", "text/javascript; charset=utf-8"},
        {"mjs", "text/javascript; charset=utf-8"},
        {"json", "application/json"},          {"png", "image/png"},
        {"jpg", "image/jpeg"},                 {"jpeg", "image/jpeg"},
        {"gif", "image/gif"},                  {"webp", "image/webp"},
        {"svg", "image/svg+xml"},              {"ico", "image/x-icon"},
        {"woff", "font/woff"},                 {"woff2", "font/woff2"},
        {"ttf", "font/ttf"},                   {"otf", "font/otf"},
        {"mp4", "video/mp4"},                  {"webm", "video/webm"},
        {"mp3", "audio/mpeg"},                 {"wav", "audio/wav"},
        {"ogg", "audio/ogg"},                  {"wasm", "application/wasm"},
    };
    for (const auto& [ext, type] : kTable)
        if (suffix == QLatin1String(ext)) return type;
    return "application/octet-stream";
}

/// The page-facing API. Kept tiny: one event source, absolute scroll, plus a CSS variable and
/// a DOM event so a page can drive its own layout instead of the document scroll.
///
/// Served as its own file (not inline) so a page with `Content-Security-Policy: script-src
/// 'self'` still runs it; only pages that forbid external scripts block it.
QByteArray scrollScript(uint64_t clipId, const std::string& token) {
    QByteArray script;
    script += "(function(){";
    script += "function targetInfo(){";
    script += "var d=document.documentElement,b=document.body||d;";
    script += "var root=document.scrollingElement||d;";
    script += "var pageMax=Math.max(root.scrollHeight,d.scrollHeight,b?b.scrollHeight:0)-window.innerHeight;";
    script += "if(pageMax<0)pageMax=0;";
    script += "if(pageMax>0)return {el:root,body:b,root:true,max:pageMax};";
    script += "var best=null,bestMax=0,all=document.querySelectorAll('*');";
    script += "for(var i=0;i<all.length;i++){var el=all[i];";
    script += "if(el.clientWidth<=0||el.clientHeight<=0)continue;";
    script += "var m=el.scrollHeight-el.clientHeight;";
    script += "if(m>bestMax){bestMax=m;best=el;}";
    script += "}";
    script += "return best?{el:best,body:null,root:false,max:bestMax}:null;";
    script += "}";
    script += "function setFraction(f){";
    script += "f=Math.max(0,Math.min(1,f));window.ronaScroll=f;";
    script += "var info=targetInfo(),pos=0,max=0;";
    script += "if(info){max=info.max;pos=f*max;";
    script += "if(info.root){";
    script += "try{window.scrollTo(0,pos);}catch(err){}";
    script += "try{info.el.scrollTop=pos;}catch(err){}";
    script += "if(info.body&&info.body!==info.el){try{info.body.scrollTop=pos;}catch(err){}}";
    script += "}else{try{info.el.scrollTop=pos;}catch(err){}}";
    script += "}";
    script += "var d=document.documentElement;";
    script += "if(d&&d.style)d.style.setProperty('--rona-scroll',f);";
    script += "document.dispatchEvent(new CustomEvent('ronascroll',";
    script += "{detail:{fraction:f,y:f*max}}));";
    script += "}";
    script += "function scrollByPixels(delta){";
    script += "var info=targetInfo();if(!info)return;";
    script += "var cur=0;";
    script += "if(info.root){";
    script += "cur=Math.max(window.scrollY||0,window.pageYOffset||0,";
    script += "info.el.scrollTop||0,info.body?info.body.scrollTop||0:0);";
    script += "}else{cur=info.el.scrollTop||0;}";
    script += "setFraction((cur+delta)/info.max);";
    script += "}";
    script += "var pending=null,ready=false;";
    script += "function receive(f){if(ready)setFraction(f);else pending=f;}";
    script += "if(document.readyState==='loading'){";
    script += "document.addEventListener('DOMContentLoaded',function(){ready=true;";
    script += "if(pending!==null){setFraction(pending);pending=null;}});";
    script += "}else{ready=true;}";
    script += "var es=new EventSource('/sse/";
    script += QByteArray::fromStdString(token);
    script += "?id=" + QByteArray::number(static_cast<qulonglong>(clipId)) + "');";
    script += "es.onmessage=function(e){var s=e.data;";
    script += "if(s.indexOf('by:')===0){var p=parseFloat(s.slice(3));";
    script += "if(isFinite(p)){if(ready)scrollByPixels(p);}return;}";
    script += "var f=parseFloat(s);if(!isFinite(f))return;receive(f);};";
    script += "})();";
    return script;
}

QByteArray scrollScript(const Entry& entry) {
    return scrollScript(entry.clipId, entry.token);
}

/// Wraps console.log/warn/error and window.onerror, and posts each line back to the
/// editor's console panel. Kept inline: it must run before the page's own scripts.
QByteArray consoleBridge(const std::string& token) {
    QByteArray script = "<script>(function(){var t=";
    script += QByteArray::fromStdString(token).prepend('"').append('"');
    script += ";function send(k,a){try{var m=k+': '+Array.prototype.map.call(a,function(v){"
              "try{return typeof v==='object'?JSON.stringify(v):String(v)}catch(e){return "
              "String(v)}}).join(' ');fetch('/log/'+t+'?m='+encodeURIComponent(m));}catch(e){}}"
              "['log','warn','error'].forEach(function(k){var o=console[k];console[k]=function(){"
              "send(k,arguments);o.apply(console,arguments);};});"
              "window.addEventListener('error',function(e){send('error',[e.message+' ('+("
              "e.filename||'')+':'+(e.lineno||0)+')']);});})();</";
    script += "script>";
    return script;
}

QByteArray injectedTag(const Entry& entry) {
    return "<script data-rona-scroll=\"1\" src=\"/t/" + QByteArray::fromStdString(entry.token) +
           "/__rona_scroll.js\"></script>";
}

void respond(QTcpSocket* socket, const QByteArray& status, const QByteArray& type,
             const QByteArray& body) {
    QByteArray head = "HTTP/1.1 " + status + "\r\n";
    head += "Content-Type: " + type + "\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\n";
    head += "Connection: close\r\n\r\n";
    socket->write(head);
    socket->write(body);
    socket->disconnectFromHost();
}

void respondText(QTcpSocket* socket, const char* status, const char* text) {
    respond(socket, status, "text/plain; charset=utf-8", text);
}

class Server final : public QTcpServer {
public:
    void incomingConnection(qintptr handle) override {
        auto* socket = new QTcpSocket(this);
        if (!socket->setSocketDescriptor(handle)) {
            socket->deleteLater();
            return;
        }
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer] {
            if (socket->property("handled").toBool()) return;
            buffer->append(socket->readAll());
            const int headerEnd = buffer->indexOf("\r\n\r\n");
            if (headerEnd < 0) {
                if (buffer->size() > kMaxRequest) socket->abort();
                return;
            }
            const QByteArray request = buffer->left(headerEnd);
            buffer->clear();
            socket->setProperty("handled", true);
            handleRequest(socket, request);
        });
        connect(socket, &QTcpSocket::disconnected, socket, [socket] {
            for (auto it = g_subscribers.begin(); it != g_subscribers.end(); ++it) {
                if (it->socket == socket) {
                    g_subscribers.erase(it);
                    break;
                }
            }
            socket->deleteLater();
        });
    }

private:
    static void handleRequest(QTcpSocket* socket, const QByteArray& request) {
        const QList<QByteArray> parts = request.split(' ');
        if (parts.size() < 2 || parts[0] != "GET") {
            respondText(socket, "405 Method Not Allowed", "GET only");
            return;
        }

        QByteArray target = parts[1];
        if (std::getenv("RONA_HTML_TRACE")) {
            std::fprintf(stderr, "rona-html: GET %s\n", target.constData());
            std::fflush(stderr);
        }
        QByteArray query;
        const int question = target.indexOf('?');
        if (question >= 0) {
            query = target.mid(question + 1);
            target.truncate(question);
        }

        if (target.startsWith("/code/")) {
            serveCodePage(socket, target.mid(6));
            return;
        }
        if (target.startsWith("/log/")) {
            handleLog(socket, target.mid(5), query);
            return;
        }
        if (target.startsWith("/sse/")) {
            serveEvents(socket, target.mid(5), query);
            return;
        }
        if (target.startsWith("/t/")) {
            serveFile(socket, target.mid(3));
            return;
        }
        // A page that references files by absolute path (src="/assets/x.png") asks the
        // server root. The Referer still carries the page URL, which names the right root.
        const int referer = request.indexOf("Referer: ");
        if (referer >= 0 && target.startsWith('/')) {
            const QByteArray line = request.mid(referer + 9).split('\r').value(0);
            const int marker = line.indexOf("/t/");
            if (marker >= 0) {
                const QByteArray rest = line.mid(marker + 3);
                const int slash = rest.indexOf('/');
                if (slash > 0) {
                    serveEntry(socket, rest.left(slash), target.mid(1));
                    return;
                }
            }
        }
        // Absolute paths (src="/assets/x.png") land on the server root. The Referer names the
        // page they belong to; without one, fall back to the page served last.
        std::string fallbackToken;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            fallbackToken = g_lastToken;
        }
        if (!fallbackToken.empty() && target.startsWith('/')) {
            serveEntry(socket, QByteArray::fromStdString(fallbackToken), target.mid(1));
            return;
        }
        if (std::getenv("RONA_HTML_TRACE")) {
            std::fprintf(stderr, "rona-html: 404 %s\n%s\n", target.constData(),
                         request.constData());
            std::fflush(stderr);
        }
        respondText(socket, "404 Not Found", "not found");
    }

    static Entry entryForToken(const std::string& token) {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const auto& [id, entry] : g_entries)
            if (entry.token == token) return entry;
        return {};
    }

    static void serveCodePage(QTcpSocket* socket, const QByteArray& tokenAndPath) {
        QByteArray token = tokenAndPath;
        const bool wantsScript = token.endsWith("/script.js");
        if (wantsScript) token.chop(10);
        std::string document;
        std::string script;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const auto it = g_code.find(token.toStdString());
            if (it != g_code.end()) {
                document = it->second.document;
                script = it->second.js;
            }
        }
        if (wantsScript) {
            if (script.empty()) {
                respondText(socket, "404 Not Found", "no script");
                return;
            }
            respond(socket, "200 OK", "text/javascript; charset=utf-8",
                    QByteArray::fromStdString(script));
            return;
        }
        if (document.empty()) {
            respondText(socket, "404 Not Found", "unknown page");
            return;
        }
        respond(socket, "200 OK", "text/html; charset=utf-8",
                QByteArray::fromStdString(document));
    }

    static void handleLog(QTcpSocket* socket, const QByteArray& token, const QByteArray& query) {
        QByteArray message;
        for (const QByteArray& pair : query.split('&')) {
            if (!pair.startsWith("m=")) continue;
            message = QUrl::fromPercentEncoding(pair.mid(2)).toUtf8();
        }
        if (!message.isEmpty()) {
            std::lock_guard<std::mutex> lock(g_mutex);
            const auto page = g_code.find(token.toStdString());
            if (page != g_code.end()) {
                auto& lines = g_logs[page->second.clipId];
                lines.push_back(message.toStdString());
                while (lines.size() > 200) lines.pop_front();
            }
        }
        respondText(socket, "204 No Content", "");
    }

    static bool validTokenForClip(const std::string& token, uint64_t clipId) {
        if (token.empty() || clipId == 0) return false;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (const auto code = g_code.find(token); code != g_code.end())
            return code->second.clipId == clipId;
        for (const auto& [id, entry] : g_entries) {
            (void)id;
            if (entry.token == token) return entry.clipId == clipId;
        }
        return false;
    }

    static void serveEvents(QTcpSocket* socket, const QByteArray& token, const QByteArray& query) {
        uint64_t clipId = 0;
        for (const QByteArray& pair : query.split('&')) {
            if (!pair.startsWith("id=")) continue;
            clipId = pair.mid(3).toULongLong();
        }
        if (!validTokenForClip(token.toStdString(), clipId)) {
            respondText(socket, "404 Not Found", "unknown page");
            return;
        }

        QByteArray head = "HTTP/1.1 200 OK\r\n";
        head += "Content-Type: text/event-stream; charset=utf-8\r\n";
        head += "Cache-Control: no-store\r\n";
        head += "Connection: keep-alive\r\n\r\n";
        socket->write(head);

        double fraction = 0.0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const auto it = g_scroll.find(clipId);
            if (it != g_scroll.end()) fraction = it->second;
        }
        socket->write("data: " + QByteArray::number(fraction, 'f', 4) + "\n\n");
        socket->flush();
        g_subscribers.push_back({socket, clipId});
    }

    static void serveFile(QTcpSocket* socket, const QByteArray& rest) {
        const int slash = rest.indexOf('/');
        if (slash <= 0) {
            respondText(socket, "404 Not Found", "bad path");
            return;
        }
        serveEntry(socket, rest.left(slash), rest.mid(slash + 1));
    }

    static void serveEntry(QTcpSocket* socket, const QByteArray& token,
                           const QByteArray& rawRelative) {
        const QString relative = QUrl::fromPercentEncoding(rawRelative);
        if (relative.isEmpty() || relative.contains(QStringLiteral("..")) ||
            relative.startsWith('/')) {
            respondText(socket, "404 Not Found", "bad path");
            return;
        }

        const Entry entry = entryForToken(token.toStdString());
        if (entry.token.empty()) {
            respondText(socket, "404 Not Found", "unknown page");
            return;
        }

        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_lastToken = entry.token;
        }
        const QString root = QString::fromStdString(entry.root);
        if (relative == QStringLiteral("__rona_scroll.js")) {
            respond(socket, "200 OK", "text/javascript; charset=utf-8",
                    scrollScript(entry));
            return;
        }
        const QString path = QDir(root).filePath(relative);
        if (!path.startsWith(root, Qt::CaseInsensitive)) {
            respondText(socket, "403 Forbidden", "outside root");
            return;
        }

        QFile file(path);
        if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
            respondText(socket, "404 Not Found", "missing file");
            return;
        }
        QByteArray body = file.readAll();
        const QString suffix = QFileInfo(path).suffix().toLower();
        if ((suffix == QStringLiteral("html") || suffix == QStringLiteral("htm")) &&
            !body.contains("data-rona-scroll")) {
            // Injected before </head> when there is one, otherwise in front of the document.
            const QByteArray script = injectedTag(entry);
            const int head = body.indexOf("</head>");
            body = head >= 0 ? body.left(head) + script + body.mid(head) : script + body;
        }
        respond(socket, "200 OK", mimeFor(suffix), body);
    }
};

} // namespace

void start() {
    if (g_server) return;
    auto* server = new Server();
    if (!server->listen(QHostAddress::LocalHost, 0)) {
        std::fprintf(stderr, "rona-html: could not start the page server\n");
        delete server;
        return;
    }
    g_server = server;
    g_port = server->serverPort();
    std::fprintf(stderr, "rona-html: serving pages on 127.0.0.1:%d\n", g_port);
}

void stop() {
    if (!g_server) return;
    g_subscribers.clear();
    g_server->close();
    delete g_server;
    g_server = nullptr;
    g_port = 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_entries.clear();
    g_scroll.clear();
    g_code.clear();
    g_logs.clear();
}

bool running() { return g_server != nullptr; }

int port() { return g_port; }

std::string serve(uint64_t clipId, const std::string& localFile) {
    if (!g_server || clipId == 0 || localFile.empty()) return {};
    QString file = QString::fromStdString(localFile);
    if (file.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
        file = QUrl(file).toLocalFile();
    file = QFileInfo(file).absoluteFilePath();
    if (file.isEmpty() || !QFileInfo::exists(file)) return {};

    std::lock_guard<std::mutex> lock(g_mutex);
    auto& entry = g_entries[clipId];
    entry.clipId = clipId;
    if (entry.file != file.toStdString()) {
        entry.file = file.toStdString();
        entry.root = QFileInfo(file).absolutePath().toStdString();
    }
    if (entry.token.empty()) {
        // A stable token per clip keeps the page's EventSource alive across reloads.
        entry.token =
            QString::number(QRandomGenerator::global()->generate64(), 16).toStdString();
    }
    const QString name = QFileInfo(file).fileName();
    // Cache-buster: when the file on disk changes (an edited
    // page), the served URL changes too, so re-sending the source settings makes the
    // browser source reload instead of keeping the old page. The request handler strips the
    // query before resolving the file.
    const qint64 version = QFileInfo(file).lastModified().toMSecsSinceEpoch();
    const std::string url = "http://127.0.0.1:" + std::to_string(g_port) + "/t/" +
                            entry.token + "/" +
                            QUrl::toPercentEncoding(name).toStdString() + "?v=" +
                            std::to_string(version);
    std::fprintf(stderr, "rona-html: clip %llu served as %s\n",
                 static_cast<unsigned long long>(clipId), url.c_str());
    return url;
}

std::string serveCode(uint64_t clipId, const std::string& token, const std::string& html,
                      const std::string& css, const std::string& js, uint64_t version) {
    if (!g_server || clipId == 0 || token.empty()) return {};
    const std::string scriptUrl =
        "/code/" + token + "/script.js?v=" + std::to_string(version);
    std::string document = core::buildCodeDocument(html, css, js, scriptUrl);
    // The console bridge must exist before the page's own scripts run, otherwise the
    // first console.log of the page is sent to a console object that is not wrapped yet.
    const std::string bridge = consoleBridge(token).toStdString();
    // Inline pages need the same scroll channel as file pages: inject the EventSource
    // script directly (the token is registered in g_code, not g_entries).
    const QByteArray scroll = scrollScript(clipId, token);
    const std::string scrollTag =
        "<script data-rona-scroll=\"1\">" + scroll.toStdString() + "</script>";
    const std::string injections = bridge + scrollTag;
    std::string lower = document;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const size_t headEnd = lower.find("</head>");
    if (headEnd != std::string::npos)
        document.insert(headEnd, injections);
    else
        document = injections + document;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_code[token] = CodePage{clipId, std::move(document), js};
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(g_port) + "/code/" + token +
                            "?v=" + std::to_string(version);
    std::fprintf(stderr, "rona-html: clip %llu inline page %s\n",
                 static_cast<unsigned long long>(clipId), url.c_str());
    return url;
}

std::vector<std::string> logs(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_logs.find(clipId);
    if (it == g_logs.end()) return {};
    return std::vector<std::string>(it->second.begin(), it->second.end());
}

void clearLogs(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_logs.erase(clipId);
}

std::string localFile(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_entries.find(clipId);
    return it != g_entries.end() ? it->second.file : std::string();
}

void forget(uint64_t clipId) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_entries.erase(clipId);
        g_scroll.erase(clipId);
    }
    for (auto it = g_subscribers.begin(); it != g_subscribers.end();) {
        if (it->clipId == clipId)
            it = g_subscribers.erase(it);
        else
            ++it;
    }
}

void setScroll(uint64_t clipId, double fraction) {
    if (clipId == 0) return;
    fraction = std::clamp(fraction, 0.0, 1.0);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto it = g_scroll.find(clipId);
        if (it != g_scroll.end() && std::fabs(it->second - fraction) < 0.0005) return;
        g_scroll[clipId] = fraction;
    }
    const QByteArray message = "data: " + QByteArray::number(fraction, 'f', 4) + "\n\n";
    for (const Subscriber& subscriber : g_subscribers) {
        if (subscriber.clipId != clipId || !subscriber.socket) continue;
        subscriber.socket->write(message);
        subscriber.socket->flush();
    }
}

void scrollBy(uint64_t clipId, double pixels) {
    if (clipId == 0 || !std::isfinite(pixels) || std::fabs(pixels) < 0.01) return;
    const QByteArray message = "data: by:" + QByteArray::number(pixels, 'f', 2) + "\n\n";
    for (const Subscriber& subscriber : g_subscribers) {
        if (subscriber.clipId != clipId || !subscriber.socket) continue;
        subscriber.socket->write(message);
        subscriber.socket->flush();
    }
}

double scroll(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_scroll.find(clipId);
    return it != g_scroll.end() ? it->second : 0.0;
}

bool serves(uint64_t clipId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_entries.count(clipId) > 0) return true;
    for (const auto& [token, page] : g_code) {
        (void)token;
        if (page.clipId == clipId) return true;
    }
    return false;
}

} // namespace rona::render::html
