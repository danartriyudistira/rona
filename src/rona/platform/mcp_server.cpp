#include "rona/platform/mcp_server.h"

#include <algorithm>
#include <cstdlib>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include "rona/engine/audio_engine.h"
#include "rona/platform/preferences.h"
#include "rona/platform/spout_sender.h"
#include "rona/ui/main_window.h"

namespace rona::platform {

struct McpServer::Impl {
    QTcpServer server;
    uint16_t port = 0;
    ui::MainWindow* window = nullptr;

    QJsonObject status() const {
        const auto& audio = render::AudioEngine::instance();
        QJsonArray outputs;
        for (const auto& channel : audio.asioOutputChannels()) {
            QJsonObject item;
            item["index"] = channel.index;
            item["name"] = QString::fromStdString(channel.name);
            item["sampleType"] = channel.sampleType;
            outputs.append(item);
        }
        QJsonObject result;
        result["audioRunning"] = audio.running();
        result["asioActive"] = audio.asioActive();
        result["sampleRate"] = audio.asioSampleRate();
        result["bufferFrames"] = audio.asioBufferFrames();
        result["mixBlockFrames"] = audio.mixBlockFrames();
        result["estimatedLatencyMs"] = audio.estimatedOutputLatencyMs();
        result["masterOutputPair"] = audio.masterOutputPair();
        result["asioUnderruns"] = static_cast<qint64>(audio.asioUnderruns());
        result["asioDroppedBlocks"] = static_cast<qint64>(audio.asioDroppedBlocks());
        result["asioQueueFrames"] = static_cast<qint64>(audio.asioQueueFrames());
        result["nodeGraphQueueFrames"] = static_cast<qint64>(audio.nodeGraphQueueFrames());
        result["nodeGraphDroppedBlocks"] = static_cast<qint64>(audio.nodeGraphDroppedBlocks());
        result["audioPeak"] = audio.peak();
        result["transportBeat"] = audio.transportBeat();
        result["transportEventsFired"] =
            static_cast<qint64>(audio.transportEventsFired());
        result["transportEventsDropped"] =
            static_cast<qint64>(audio.transportEventsDropped());
        result["lastTransportEventOffsetMs"] = audio.lastTransportEventOffsetMs();
        result["outputs"] = outputs;
        return result;
    }

    /// Video-sharing output state: Spout on Windows (same facade also backs Syphon on macOS).
    QJsonObject videoStatus() const {
        const SpoutSender::Status state = SpoutSender::instance().status();
        QJsonObject result;
        result["supported"] = state.supported;
        result["enabled"] = state.enabled;
        result["active"] = state.active;
        result["name"] = QString::fromStdString(state.name);
        result["width"] = state.width;
        result["height"] = state.height;
        result["frames"] = static_cast<qint64>(state.frames);
        result["error"] = QString::fromStdString(state.error);
#ifdef __APPLE__
        result["backend"] = QStringLiteral("syphon");
#else
        result["backend"] = QStringLiteral("spout");
#endif
        return result;
    }

    QJsonObject request(const QJsonObject& input) {
        const QString method = input.value("method").toString();
        if (method == QStringLiteral("audio.status")) return status();
        if (method == QStringLiteral("video.status")) return videoStatus();
        if (method == QStringLiteral("video.set_output")) {
            Preferences& prefs = Preferences::instance();
            if (!input.contains("enabled") && !input.contains("name"))
                return QJsonObject{
                    {"error", QStringLiteral("video.set_output needs enabled and/or name")}};
            bool enabled = prefs.video.spoutEnabled;
            if (input.contains("enabled")) enabled = input.value("enabled").toBool(enabled);
            std::string name = prefs.video.spoutSenderName;
            if (input.value("name").isString()) {
                const QString trimmed = input.value("name").toString().trimmed();
                if (!trimmed.isEmpty()) name = trimmed.toStdString();
            }
            prefs.video.spoutEnabled = enabled;
            prefs.video.spoutSenderName = name;
            const bool saved = prefs.save();
            SpoutSender::instance().configure(enabled, name);
            QJsonObject result = videoStatus();
            result["changed"] = true;
            result["saved"] = saved;
            return result;
        }
        if (method == QStringLiteral("audio.set_master_output")) {
            const int pair = std::clamp(input.value("pair").toInt(0), 0, 31);
            render::AudioEngine::instance().setMasterOutputPair(pair);
            QJsonObject result = status();
            result["changed"] = true;
            return result;
        }
        if (method == QStringLiteral("project.open")) {
            if (!window) return QJsonObject{{"error", "RONA window is not ready"}};
            window->openProjectPath(input.value("path").toString());
            return QJsonObject{{"opened", true}, {"path", input.value("path").toString()}};
        }
        if (method == QStringLiteral("composition.launch_column")) {
            if (!window) return QJsonObject{{"error", "RONA window is not ready"}};
            window->launchColumn(input.value("column").toInt(0));
            return QJsonObject{{"launched", true}, {"column", input.value("column").toInt(0)}};
        }
        if (method == QStringLiteral("composition.trigger")) {
            if (!window) return QJsonObject{{"error", "RONA window is not ready"}};
            const int layer = input.value("layer").toInt(0);
            const int column = input.value("column").toInt(0);
            const bool triggered = window->trigger(layer, column);
            return QJsonObject{{"triggered", triggered}, {"layer", layer}, {"column", column}};
        }
        if (method == QStringLiteral("timeline.commands")) {
            if (!window) return QJsonObject{{"error", "RONA window is not ready"}};
            const QByteArray json =
                QByteArray::fromStdString(window->timelineCommandCatalogJson());
            const QJsonDocument document = QJsonDocument::fromJson(json);
            return QJsonObject{{"commands", document.array()}};
        }
        if (method == QStringLiteral("timeline.command")) {
            if (!window) return QJsonObject{{"error", "RONA window is not ready"}};
            const QString id = input.value("id").toString();
            if (id.isEmpty())
                return QJsonObject{{"error", QStringLiteral("timeline.command needs id")}};
            const QJsonObject params = input.value("params").toObject();
            const QByteArray paramsJson = QJsonDocument(params).toJson(QJsonDocument::Compact);
            std::string resultJson;
            std::string error;
            const bool ok = window->executeTimelineCommand(
                id.toStdString(), paramsJson.toStdString(), &resultJson, &error);
            if (!ok && resultJson.empty())
                return QJsonObject{{"ok", false},
                                   {"error", QString::fromStdString(error)}};
            const QJsonDocument resultDoc =
                QJsonDocument::fromJson(QByteArray::fromStdString(resultJson));
            return resultDoc.object();
        }
        QJsonObject error;
        error["error"] = QStringLiteral("unknown method");
        return error;
    }

    void attach(QTcpSocket* socket) {
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
            while (socket->canReadLine()) {
                const QByteArray line = socket->readLine().trimmed();
                QJsonParseError parseError{};
                const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
                QJsonObject response;
                if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
                    response["error"] = QStringLiteral("invalid JSON request");
                } else {
                    response = request(document.object());
                }
                socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact));
                socket->write("\n");
                socket->flush();
            }
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
};

McpServer& McpServer::instance() {
    static McpServer server;
    return server;
}

McpServer::~McpServer() {
    stop();
    delete impl_;
}

void McpServer::start(uint16_t requestedPort) {
    if (impl_) return;
    // Optional override so a test/second instance can expose its own control port
    // without colliding with the main instance's default 17890.
    if (const char* envPort = std::getenv("RONA_MCP_PORT"); envPort && *envPort) {
        const long parsed = std::strtol(envPort, nullptr, 10);
        if (parsed > 0 && parsed < 65536) requestedPort = static_cast<uint16_t>(parsed);
    }
    impl_ = new Impl();
    QObject::connect(&impl_->server, &QTcpServer::newConnection, &impl_->server, [this] {
        while (impl_->server.hasPendingConnections())
            impl_->attach(impl_->server.nextPendingConnection());
    });
    if (impl_->server.listen(QHostAddress::LocalHost, requestedPort))
        impl_->port = static_cast<uint16_t>(impl_->server.serverPort());
    else {
        delete impl_;
        impl_ = nullptr;
    }
}

void McpServer::stop() {
    if (!impl_) return;
    impl_->server.close();
    delete impl_;
    impl_ = nullptr;
}

void McpServer::setMainWindow(ui::MainWindow* window) {
    if (impl_) impl_->window = window;
}

bool McpServer::running() const { return impl_ && impl_->server.isListening(); }
uint16_t McpServer::port() const { return impl_ ? impl_->port : 0; }

} // namespace rona::platform
