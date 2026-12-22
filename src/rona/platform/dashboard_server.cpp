#include "rona/platform/dashboard_server.h"

#include "rona/platform/paths.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <memory>

namespace rona::platform {
namespace {

constexpr int kMaxHeader = 32768;
constexpr qint64 kMaxBody = 4 * 1024 * 1024;

QByteArray mimeFor(const QString& suffix) {
    if (suffix == QStringLiteral("html") || suffix == QStringLiteral("htm"))
        return "text/html; charset=utf-8";
    if (suffix == QStringLiteral("css")) return "text/css; charset=utf-8";
    if (suffix == QStringLiteral("js") || suffix == QStringLiteral("mjs"))
        return "text/javascript; charset=utf-8";
    if (suffix == QStringLiteral("json")) return "application/json; charset=utf-8";
    if (suffix == QStringLiteral("png")) return "image/png";
    if (suffix == QStringLiteral("svg")) return "image/svg+xml";
    if (suffix == QStringLiteral("ico")) return "image/x-icon";
    return "application/octet-stream";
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

void respondJson(QTcpSocket* socket, const char* status, const nlohmann::json& payload) {
    respond(socket, status, "application/json; charset=utf-8",
            QByteArray::fromStdString(payload.dump()));
}

QString assetRoot() {
    const QStringList candidates{
        Paths::resourceDir() + QStringLiteral("/dashboard"),
        QCoreApplication::applicationDirPath() + QStringLiteral("/resources/dashboard"),
        QDir::currentPath() + QStringLiteral("/resources/dashboard")};
    for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate + QStringLiteral("/index.html"))) return candidate;
    }
    return candidates.front();
}

} // namespace

class DashboardServer::Impl final : public QTcpServer {
public:
    explicit Impl(DashboardServer* owner) : owner_(owner) {}

    DashboardServer* owner_ = nullptr;

    void incomingConnection(qintptr handle) override {
        auto* socket = new QTcpSocket(this);
        if (!socket->setSocketDescriptor(handle)) {
            socket->deleteLater();
            return;
        }
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
            if (socket->property("handled").toBool()) return;
            buffer->append(socket->readAll());
            const int headerEnd = buffer->indexOf("\r\n\r\n");
            if (headerEnd < 0) {
                if (buffer->size() > kMaxHeader) socket->abort();
                return;
            }
            const QByteArray headers = buffer->left(headerEnd);
            const QList<QByteArray> lines = headers.split('\n');
            if (lines.isEmpty()) {
                respondJson(socket, "400 Bad Request", nlohmann::json{{"ok", false}});
                socket->setProperty("handled", true);
                return;
            }
            const QList<QByteArray> requestLine = lines.front().trimmed().split(' ');
            if (requestLine.size() < 2) {
                respondJson(socket, "400 Bad Request", nlohmann::json{{"ok", false}});
                socket->setProperty("handled", true);
                return;
            }
            const QByteArray method = requestLine[0];
            QByteArray target = requestLine[1];
            const int question = target.indexOf('?');
            if (question >= 0) target.truncate(question);
            qint64 contentLength = 0;
            for (int i = 1; i < lines.size(); ++i) {
                const QByteArray line = lines[i].trimmed();
                const int colon = line.indexOf(':');
                if (colon <= 0) continue;
                if (line.left(colon).trimmed().toLower() == "content-length") {
                    contentLength = line.mid(colon + 1).trimmed().toLongLong();
                    break;
                }
            }
            if (contentLength < 0 || contentLength > kMaxBody) {
                respondJson(socket, "413 Payload Too Large", nlohmann::json{{"ok", false}});
                socket->setProperty("handled", true);
                return;
            }
            const qint64 bodyStart = headerEnd + 4;
            if (method == "POST" && buffer->size() < bodyStart + contentLength) return;
            const QByteArray body = method == "POST"
                                        ? buffer->mid(static_cast<qsizetype>(bodyStart),
                                                      static_cast<qsizetype>(contentLength))
                                        : QByteArray();
            socket->setProperty("handled", true);
            handleRequest(socket, method, target, body);
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }

    void handleRequest(QTcpSocket* socket, const QByteArray& method, const QByteArray& rawTarget,
                       const QByteArray& body) {
        if (method == "GET" && rawTarget == "/api/state") {
            nlohmann::json payload = nlohmann::json::object();
            if (owner_->stateProvider_) {
                try {
                    payload = owner_->stateProvider_();
                } catch (const std::exception& ex) {
                    respondJson(socket, "500 Internal Server Error",
                                nlohmann::json{{"ok", false}, {"error", ex.what()}});
                    return;
                }
            }
            respondJson(socket, "200 OK", payload);
            return;
        }
        if (method == "POST" && rawTarget == "/api/dashboard") {
            nlohmann::json config;
            try {
                config = nlohmann::json::parse(body.begin(), body.end());
            } catch (const std::exception& ex) {
                respondJson(socket, "400 Bad Request",
                            nlohmann::json{{"ok", false}, {"error", ex.what()}});
                return;
            }
            std::string error;
            const bool ok = owner_->applyHandler_ ? owner_->applyHandler_(config, &error) : false;
            if (!ok) {
                respondJson(socket, "400 Bad Request",
                            nlohmann::json{{"ok", false},
                                           {"error", error.empty() ? "apply failed" : error}});
                return;
            }
            respondJson(socket, "200 OK", nlohmann::json{{"ok", true}});
            return;
        }
        if (method == "POST" && rawTarget == "/api/learn") {
            try {
                const nlohmann::json request = nlohmann::json::parse(body.begin(), body.end());
                const uint64_t controlId = request.value("control_id", uint64_t{0});
                const int cellIndex = request.value("cell_index", 0);
                if (owner_->learnHandler_ && controlId != 0)
                    owner_->learnHandler_(controlId, cellIndex);
                respondJson(socket, "200 OK", nlohmann::json{{"ok", controlId != 0}});
            } catch (const std::exception& ex) {
                respondJson(socket, "400 Bad Request",
                            nlohmann::json{{"ok", false}, {"error", ex.what()}});
            }
            return;
        }
        if (method != "GET") {
            respondJson(socket, "405 Method Not Allowed",
                        nlohmann::json{{"ok", false}, {"error", "method not allowed"}});
            return;
        }
        QByteArray path = rawTarget;
        if (path == "/" || path.isEmpty()) path = "/index.html";
        const QString relative = QString::fromUtf8(path.mid(1));
        if (relative.contains(QStringLiteral("..")) || relative.startsWith('/')) {
            respondJson(socket, "404 Not Found", nlohmann::json{{"ok", false}, {"error", "not found"}});
            return;
        }
        const QString root = assetRoot();
        const QString filePath = QDir(root).filePath(QDir::cleanPath(relative));
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            respond(socket, "404 Not Found", "text/plain; charset=utf-8", "Not found");
            return;
        }
        const QByteArray content = file.readAll();
        respond(socket, "200 OK", mimeFor(QFileInfo(filePath).suffix().toLower()), content);
    }
};

DashboardServer::DashboardServer(QObject* parent) : QObject(parent) {}
DashboardServer::~DashboardServer() {
    stop();
    delete impl_;
    impl_ = nullptr;
}

bool DashboardServer::start(QString* error) {
    if (error) error->clear();
    if (running()) return true;
    if (!impl_) impl_ = new Impl(this);
    if (!impl_->listen(QHostAddress::LocalHost, 0)) {
        if (error) *error = impl_->errorString();
        return false;
    }
    url_ = QStringLiteral("http://127.0.0.1:%1/").arg(impl_->serverPort());
    return true;
}

void DashboardServer::stop() {
    if (impl_) impl_->close();
    url_.clear();
}

bool DashboardServer::running() const {
    return impl_ && impl_->isListening();
}

} // namespace rona::platform
