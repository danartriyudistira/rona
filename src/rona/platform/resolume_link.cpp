#include "rona/platform/resolume_link.h"

#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "rona/domain/resolume_osc.h"

namespace rona::platform {

struct ResolumeLink::Impl {
    ResolumeLink* owner = nullptr;

    ResolumeLinkConfig config;
    bool enabled = false;
    bool topologyDetected = false;
    int detectedLayers = 0;
    int detectedColumns = 0;
    int fallbackLayers = 16;
    int fallbackColumns = 16;

    QUdpSocket* udp = nullptr;
    QHostAddress peerAddress;
    QString addressError;
    QString oscError;

    QNetworkAccessManager* network = nullptr;
    QNetworkReply* discoveryReply = nullptr;
    QTimer* discoveryTimer = nullptr;
    QTimer* oscProbeTimer = nullptr;
    bool oscProbeValid = false;
    bool localOscListening = false;
    QStringList candidates;
    int candidateIndex = 0;
    int foundLayers = 0;
    int foundColumns = 0;
    int discoveryToken = 0;
    bool discoveryActive = false;

    bool lastSentValid = false;
    bool forceDirty = true;
    bool justConnected = false;
    std::vector<int> lastSentColumn;
    std::vector<uint64_t> lastSentGeneration;
    float lastSentBpm = -1.0f;
    // Resolume's OSC tempo address takes a normalised 0..1 float mapped to the composition's
    // tempo min..max (defaults match Arena 7: 20..500 BPM). Read live from the REST topology
    // when available.
    float tempoOscMin = 20.0f;
    float tempoOscMax = 500.0f;
    uint64_t sentCount = 0;
    QString lastSentAddress;

    int lastRonaLayers = -1;
    int lastRonaColumns = -1;
    int lastCapacityLayers = -1;
    int lastCapacityColumns = -1;
    bool lastStateValid = false;

    explicit Impl(ResolumeLink* link) : owner(link) {
        udp = new QUdpSocket(owner);
        network = new QNetworkAccessManager(owner);
        network->setProxy(QNetworkProxy::NoProxy);
        discoveryTimer = new QTimer(owner);
        discoveryTimer->setSingleShot(true);
        QObject::connect(discoveryTimer, &QTimer::timeout, owner, [this] {
            if (discoveryActive) finishDiscovery();
        });
        oscProbeTimer = new QTimer(owner);
        oscProbeTimer->setInterval(1500);
        QObject::connect(oscProbeTimer, &QTimer::timeout, owner, [this] {
            probeLocalOscPort();
        });
    }

    void probeLocalOscPort() {
        if (!enabled || !addressError.isEmpty() || !peerAddress.isLoopback()) {
            if (oscProbeValid) {
                oscProbeValid = false;
                emitStatus();
            }
            return;
        }
        QUdpSocket probe;
        const quint16 port = static_cast<quint16>(std::clamp(config.oscPort, 1, 65535));
        // If an exclusive bind succeeds, nothing is listening on this port. Used only for a
        // same-machine diagnostic: Web API detection does not prove that Resolume's OSC Input
        // is actually enabled.
        const bool bound = probe.bind(QHostAddress::AnyIPv4, port, QUdpSocket::DontShareAddress);
        if (bound) probe.close();
        const bool listening = !bound;
        if (!oscProbeValid || listening != localOscListening) {
            oscProbeValid = true;
            localOscListening = listening;
            emitStatus();
        }
    }

    ~Impl() {
        if (discoveryReply) {
            discoveryReply->abort();
            discoveryReply = nullptr;
        }
    }

    int capacityLayers() const {
        const int value = detectedLayers > 0 ? detectedLayers : fallbackLayers;
        return std::clamp(value, 1, 512);
    }

    int capacityColumns() const {
        const int value = detectedColumns > 0 ? detectedColumns : fallbackColumns;
        return std::clamp(value, 1, 1024);
    }

    void emitStatus() {
        if (owner) emit owner->statusChanged();
    }

    void setAddressError(const QString& error) {
        if (addressError == error) return;
        addressError = error;
        emitStatus();
    }

    bool resolvePeer() {
        addressError.clear();
        QString raw = config.host.trimmed();
        if (raw.isEmpty() || raw.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
            raw = QStringLiteral("127.0.0.1");
        QHostAddress address(raw);
        if (address.isNull()) {
            const QHostInfo info = QHostInfo::fromName(raw);
            if (!info.addresses().isEmpty()) address = info.addresses().front();
        }
        if (address.isNull()) {
            peerAddress = QHostAddress();
            setAddressError(QStringLiteral("Host tidak valid: %1").arg(raw));
            return false;
        }
        peerAddress = address;
        const bool ipv6 = peerAddress.protocol() == QAbstractSocket::IPv6Protocol;
        if (udp && udp->state() != QAbstractSocket::BoundState) {
            if (!udp->bind(ipv6 ? QHostAddress::AnyIPv6 : QHostAddress::AnyIPv4, 0)) {
                setAddressError(QStringLiteral("UDP bind gagal: %1").arg(udp->errorString()));
                return false;
            }
        }
        return true;
    }

    bool sendOscFloat(const QString& address, float value) {
        if (!enabled || !addressError.isEmpty() || peerAddress.isNull()) return false;
        const std::vector<uint8_t> bytes = core::encodeOscFloat(address.toStdString(), value);
        const qint64 written = udp->writeDatagram(
            reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()),
            peerAddress, static_cast<quint16>(std::clamp(config.oscPort, 1, 65535)));
        if (written < 0) {
            if (oscError != udp->errorString()) {
                oscError = udp->errorString();
                emitStatus();
            }
            return false;
        }
        if (!oscError.isEmpty()) {
            oscError.clear();
            emitStatus();
        }
        ++sentCount;
        lastSentAddress = address;
        return true;
    }

    void sendClipConnect(int layer0, int column0, float connect) {
        sendOscFloat(QStringLiteral("/composition/layers/%1/clips/%2/connect")
                         .arg(layer0 + 1)
                         .arg(column0 + 1),
                     connect);
    }

    void sendClearLayer(int layer0) {
        sendOscFloat(QStringLiteral("/composition/layers/%1/clear").arg(layer0 + 1), 1.0f);
    }

    void abortDiscovery() {
        ++discoveryToken;
        if (discoveryReply) {
            QNetworkReply* reply = discoveryReply;
            discoveryReply = nullptr;
            QObject::disconnect(reply, nullptr, owner, nullptr);
            reply->abort();
            reply->deleteLater();
        }
        if (discoveryTimer) discoveryTimer->stop();
        discoveryActive = false;
        candidates.clear();
        candidateIndex = 0;
    }

    void collectCounts(const QJsonValue& value, const QString& path) {
        if (value.isArray()) {
            const QJsonArray array = value.toArray();
            if (path.endsWith(QStringLiteral("/layers")))
                foundLayers = std::max(foundLayers, static_cast<int>(array.size()));
            else if (path.endsWith(QStringLiteral("/columns")))
                foundColumns = std::max(foundColumns, static_cast<int>(array.size()));
            else if (path.endsWith(QStringLiteral("/compositions")) && !array.isEmpty())
                collectCounts(array.at(0), path);
            return;
        }
        if (!value.isObject()) return;
        const QJsonObject object = value.toObject();
        auto readCollection = [&](const char* key, bool layers) {
            const auto it = object.find(QLatin1String(key));
            if (it == object.end()) return;
            int count = 0;
            if (it->isArray()) {
                count = static_cast<int>(it->toArray().size());
            } else if (it->isObject()) {
                const QJsonObject inner = it->toObject();
                if (const auto items = inner.find(QStringLiteral("items"));
                    items != inner.end() && items->isArray()) {
                    count = static_cast<int>(items->toArray().size());
                } else {
                    count = static_cast<int>(inner.size());
                }
            }
            if (count > 0) {
                if (layers)
                    foundLayers = std::max(foundLayers, count);
                else
                    foundColumns = std::max(foundColumns, count);
            }
        };
        readCollection("layers", true);
        readCollection("columns", false);
        if (path.endsWith(QStringLiteral("/composition/layers")) && foundLayers == 0)
            foundLayers = static_cast<int>(object.size());
        if (path.endsWith(QStringLiteral("/composition/columns")) && foundColumns == 0)
            foundColumns = static_cast<int>(object.size());
        if (const auto comp = object.find(QStringLiteral("composition"));
            comp != object.end() && (comp->isObject() || comp->isArray())) {
            collectCounts(*comp, path);
        }
    }

    void finishDiscovery() {
        if (discoveryTimer) discoveryTimer->stop();
        if (discoveryReply) {
            discoveryReply->deleteLater();
            discoveryReply = nullptr;
        }
        discoveryActive = false;
        bool changed = false;
        if (foundLayers > 0 && foundLayers != detectedLayers) {
            detectedLayers = foundLayers;
            changed = true;
        }
        if (foundColumns > 0 && foundColumns != detectedColumns) {
            detectedColumns = foundColumns;
            changed = true;
        }
        const bool nowDetected = detectedLayers > 0 && detectedColumns > 0;
        if (nowDetected != topologyDetected) {
            topologyDetected = nowDetected;
            changed = true;
        }
        if (changed) {
            forceDirty = true;
            emit owner->topologyChanged();
        }
        emitStatus();
    }

    void parseTempoRange(const QJsonObject& object) {
        const auto tc = object.find(QStringLiteral("tempocontroller"));
        if (tc == object.end() || !tc->isObject()) return;
        const QJsonObject tcObject = tc->toObject();
        const auto tempo = tcObject.find(QStringLiteral("tempo"));
        if (tempo == tcObject.end() || !tempo->isObject()) return;
        const QJsonObject range = tempo->toObject();
        const double minValue = range.value(QStringLiteral("min")).toDouble(0.0);
        const double maxValue = range.value(QStringLiteral("max")).toDouble(0.0);
        if (minValue <= 0.0 || maxValue <= minValue) return;
        const float newMin = static_cast<float>(minValue);
        const float newMax = static_cast<float>(maxValue);
        if (std::fabs(newMin - tempoOscMin) > 0.001f ||
            std::fabs(newMax - tempoOscMax) > 0.001f) {
            tempoOscMin = newMin;
            tempoOscMax = newMax;
            lastSentBpm = -1.0f;
            forceDirty = true;
        }
    }

    void handleDiscoveryReply(QNetworkReply* reply, const QString& path, int token) {
        if (token != discoveryToken || reply != discoveryReply) {
            if (reply) reply->deleteLater();
            if (reply == discoveryReply) discoveryReply = nullptr;
            return;
        }
        discoveryReply = nullptr;
        const QByteArray payload = reply->readAll();
        const bool ok = reply->error() == QNetworkReply::NoError;
        reply->deleteLater();
        if (ok && !payload.isEmpty()) {
            QJsonParseError parseError{};
            const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
            if (parseError.error == QJsonParseError::NoError) {
                if (document.isObject()) {
                    const QJsonObject root = document.object();
                    collectCounts(QJsonValue(root), path);
                    parseTempoRange(root);
                } else if (document.isArray()) {
                    // Endpoint-specific array responses (`/layers`, `/columns`, `/compositions`).
                    const QJsonArray array = document.array();
                    if (path.endsWith(QStringLiteral("/layers")))
                        foundLayers = std::max(foundLayers, static_cast<int>(array.size()));
                    else if (path.endsWith(QStringLiteral("/columns")))
                        foundColumns = std::max(foundColumns, static_cast<int>(array.size()));
                    else if (path.endsWith(QStringLiteral("/compositions")) && !array.isEmpty())
                        collectCounts(array.at(0), path);
                }
            }
        }
        if (foundLayers > 0 && foundColumns > 0) {
            finishDiscovery();
            return;
        }
        startNextCandidate();
    }

    void startNextCandidate() {
        if (!enabled) return;
        if (candidateIndex >= candidates.size()) {
            finishDiscovery();
            return;
        }
        const QString path = candidates.at(candidateIndex++);
        QString host = config.host.trimmed();
        if (host.isEmpty() || host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
            host = QStringLiteral("127.0.0.1");
        QUrl url;
        url.setScheme(QStringLiteral("http"));
        url.setHost(host);
        url.setPort(std::clamp(config.webPort, 1, 65535));
        url.setPath(path);
        QNetworkRequest request(url);
        request.setTransferTimeout(1400);
        request.setRawHeader("User-Agent", "Rona-ResolumeLink/1.0");
        QNetworkReply* reply = network->get(request);
        discoveryReply = reply;
        const int token = discoveryToken;
        QObject::connect(reply, &QNetworkReply::finished, owner,
                         [this, reply, path, token] {
                             handleDiscoveryReply(reply, path, token);
                         });
    }

    void requestTopology() {
        if (!enabled || !network) return;
        abortDiscovery();
        ++discoveryToken;
        foundLayers = 0;
        foundColumns = 0;
        discoveryActive = true;
        candidates = {QStringLiteral("/api/v1/composition"),
                      QStringLiteral("/api/v1/composition/layers"),
                      QStringLiteral("/api/v1/composition/columns"),
                      QStringLiteral("/api/v1/compositions")};
        candidateIndex = 0;
        if (discoveryTimer) discoveryTimer->start(2800);
        emitStatus();
        startNextCandidate();
    }

    void setEnabled(bool on) {
        if (enabled == on) return;
        enabled = on;
        if (enabled) {
            lastSentValid = false;
            forceDirty = true;
            justConnected = true;
            lastSentColumn.clear();
            lastSentGeneration.clear();
            lastSentBpm = -1.0f;
            oscError.clear();
            oscProbeValid = false;
            if (!resolvePeer()) return;
            if (oscProbeTimer) oscProbeTimer->start();
            probeLocalOscPort();
            requestTopology();
        } else {
            abortDiscovery();
            if (discoveryTimer) discoveryTimer->stop();
            if (oscProbeTimer) oscProbeTimer->stop();
            oscError.clear();
            oscProbeValid = false;
            localOscListening = false;
            lastSentValid = false;
            justConnected = false;
            emitStatus();
        }
    }

    void applyState(const ResolumeLinkState& state) {
        if (!enabled) return;
        const uint64_t sentBefore = sentCount;
        const int capLayers = capacityLayers();
        const int capColumns = capacityColumns();
        const bool gridChanged =
            state.layerCount != lastRonaLayers || state.columnCount != lastRonaColumns;
        const bool statusGridChanged =
            gridChanged || capLayers != lastCapacityLayers || capColumns != lastCapacityColumns;
        const bool force = forceDirty || !lastSentValid || gridChanged ||
                           capLayers != lastCapacityLayers || capColumns != lastCapacityColumns;
        lastRonaLayers = state.layerCount;
        lastRonaColumns = state.columnCount;
        lastCapacityLayers = capLayers;
        lastCapacityColumns = capColumns;
        lastStateValid = true;

        if (config.linkTriggers) {
            if (static_cast<int>(lastSentColumn.size()) < capLayers) {
                lastSentColumn.resize(static_cast<size_t>(capLayers), -1);
                lastSentGeneration.resize(static_cast<size_t>(capLayers), 0);
            } else if (static_cast<int>(lastSentColumn.size()) > capLayers) {
                const int oldSize = static_cast<int>(lastSentColumn.size());
                for (int i = capLayers; i < oldSize; ++i) {
                    if (lastSentColumn[static_cast<size_t>(i)] >= 0)
                        sendClipConnect(i, lastSentColumn[static_cast<size_t>(i)], 0.0f);
                    if (config.clearUnused) sendClearLayer(i);
                }
                lastSentColumn.resize(static_cast<size_t>(capLayers));
                lastSentGeneration.resize(static_cast<size_t>(capLayers));
            }
            const bool takeOverNow = justConnected && config.takeOverOnConnect;
            if (takeOverNow) {
                for (int i = 0; i < capLayers; ++i) {
                    sendClearLayer(i);
                    lastSentColumn[static_cast<size_t>(i)] = -1;
                    lastSentGeneration[static_cast<size_t>(i)] = 0;
                }
            } else if (force && config.clearUnused) {
                for (int i = std::max(0, state.layerCount); i < capLayers; ++i) {
                    if (lastSentColumn[static_cast<size_t>(i)] >= 0) {
                        sendClipConnect(i, lastSentColumn[static_cast<size_t>(i)], 0.0f);
                    }
                    sendClearLayer(i);
                    lastSentColumn[static_cast<size_t>(i)] = -1;
                    lastSentGeneration[static_cast<size_t>(i)] = 0;
                }
            }

            for (int layer = 0; layer < capLayers; ++layer) {
                const int previousColumn = lastSentColumn[static_cast<size_t>(layer)];
                const uint64_t previousGeneration =
                    lastSentGeneration[static_cast<size_t>(layer)];
                int targetColumn = -1;
                uint64_t targetGeneration = 0;
                if (layer < state.layerCount &&
                    layer < static_cast<int>(state.activeColumn.size())) {
                    const int col = state.activeColumn[static_cast<size_t>(layer)];
                    if (col >= 0 && col < state.columnCount && col < capColumns) {
                        targetColumn = col;
                        targetGeneration = layer < static_cast<int>(state.generation.size())
                                               ? state.generation[static_cast<size_t>(layer)]
                                               : 0;
                    }
                }
                if (targetColumn < 0 && !config.clearUnused && layer >= state.layerCount)
                    continue;
                if (targetColumn >= 0) {
                    if (previousColumn != targetColumn ||
                        previousGeneration != targetGeneration) {
                        sendClipConnect(layer, targetColumn, 1.0f);
                        lastSentColumn[static_cast<size_t>(layer)] = targetColumn;
                        lastSentGeneration[static_cast<size_t>(layer)] = targetGeneration;
                    }
                } else if (previousColumn >= 0) {
                    sendClipConnect(layer, previousColumn, 0.0f);
                    sendClearLayer(layer);
                    lastSentColumn[static_cast<size_t>(layer)] = -1;
                    lastSentGeneration[static_cast<size_t>(layer)] = 0;
                }
            }
        }

        if (config.linkBpm) {
            const float bpm = std::clamp(state.bpm, 1.0f, 400.0f);
            if (force || std::fabs(bpm - lastSentBpm) > 0.001f) {
                // Resolume's OSC address for the composition tempo is
                // /composition/tempocontroller/tempo and expects a normalised 0..1 float mapped
                // across the tempo parameter's min..max range (raw BPM is ignored).
                const float span = std::max(0.001f, tempoOscMax - tempoOscMin);
                const float normalized =
                    std::clamp((bpm - tempoOscMin) / span, 0.0f, 1.0f);
                sendOscFloat(QStringLiteral("/composition/tempocontroller/tempo"), normalized);
                lastSentBpm = bpm;
            }
        }

        lastSentValid = true;
        forceDirty = false;
        justConnected = false;
        if (statusGridChanged || sentCount != sentBefore) emitStatus();
    }
};

ResolumeLink::ResolumeLink(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>(this)) {}

ResolumeLink::~ResolumeLink() = default;

void ResolumeLink::setConfig(const ResolumeLinkConfig& config) {
    const ResolumeLinkConfig normalized = [&] {
        ResolumeLinkConfig c = config;
        c.host = c.host.trimmed();
        if (c.host.isEmpty()) c.host = QStringLiteral("127.0.0.1");
        c.oscPort = std::clamp(c.oscPort, 1, 65535);
        c.webPort = std::clamp(c.webPort, 1, 65535);
        c.fallbackLayers = std::clamp(c.fallbackLayers, 1, 512);
        c.fallbackColumns = std::clamp(c.fallbackColumns, 1, 1024);
        return c;
    }();
    const bool connectionChanged =
        impl_->config.host != normalized.host || impl_->config.oscPort != normalized.oscPort ||
        impl_->config.webPort != normalized.webPort;
    const bool gridChanged = impl_->config.fallbackLayers != normalized.fallbackLayers ||
                             impl_->config.fallbackColumns != normalized.fallbackColumns;
    impl_->config = normalized;
    impl_->fallbackLayers = normalized.fallbackLayers;
    impl_->fallbackColumns = normalized.fallbackColumns;
    if (impl_->enabled && connectionChanged) {
        impl_->forceDirty = true;
        impl_->lastSentValid = false;
        impl_->lastSentBpm = -1.0f;
        impl_->lastSentColumn.assign(static_cast<size_t>(impl_->capacityLayers()), -1);
        impl_->lastSentGeneration.assign(static_cast<size_t>(impl_->capacityLayers()), 0);
        if (impl_->resolvePeer()) {
            impl_->probeLocalOscPort();
            impl_->requestTopology();
        }
    } else if (impl_->enabled && gridChanged) {
        impl_->forceDirty = true;
    }
    emit impl_->owner->statusChanged();
}

const ResolumeLinkConfig& ResolumeLink::config() const { return impl_->config; }

void ResolumeLink::setEnabled(bool enabled) { impl_->setEnabled(enabled); }

bool ResolumeLink::enabled() const { return impl_->enabled; }

bool ResolumeLink::topologyDetected() const { return impl_->topologyDetected; }

int ResolumeLink::detectedLayers() const { return impl_->detectedLayers; }

int ResolumeLink::detectedColumns() const { return impl_->detectedColumns; }

int ResolumeLink::capacityLayers() const { return impl_->capacityLayers(); }

int ResolumeLink::capacityColumns() const { return impl_->capacityColumns(); }

QString ResolumeLink::hostAddressError() const { return impl_->addressError; }

QString ResolumeLink::statusText() const {
    if (!impl_->enabled) return QStringLiteral("Off");
    if (!impl_->addressError.isEmpty())
        return QStringLiteral("Error: %1").arg(impl_->addressError);
    const QString endpoint = QStringLiteral("OSC → %1:%2")
                                 .arg(impl_->config.host)
                                 .arg(impl_->config.oscPort);
    QString text = impl_->topologyDetected
                       ? QStringLiteral("%1 · Web API OK · Resolume %2×%3")
                             .arg(endpoint)
                             .arg(impl_->detectedLayers)
                             .arg(impl_->detectedColumns)
                       : QStringLiteral("%1 · grid %2×%3 (fallback; Web API belum terdeteksi)")
                             .arg(endpoint)
                             .arg(impl_->capacityLayers())
                             .arg(impl_->capacityColumns());
    if (!impl_->oscError.isEmpty()) text += QStringLiteral(" · OSC error: %1").arg(impl_->oscError);
    if (impl_->oscProbeValid && !impl_->localOscListening) {
        text += QStringLiteral(" · ⚠ UDP %1 belum punya listener: aktifkan OSC Input di Resolume")
                    .arg(impl_->config.oscPort);
    } else if (impl_->oscProbeValid && impl_->localOscListening) {
        text += QStringLiteral(" · OSC input Resolume terdeteksi");
    }
    if (impl_->sentCount > 0) {
        text += QStringLiteral(" · OSC terkirim %1× (terakhir %2)")
                    .arg(impl_->sentCount)
                    .arg(impl_->lastSentAddress);
    }
    if (impl_->lastStateValid &&
        (impl_->lastRonaLayers > impl_->capacityLayers() ||
         impl_->lastRonaColumns > impl_->capacityColumns())) {
        text += QStringLiteral(" · RONA %1×%2 melebihi kapasitas Resolume (layer/column di luar batas diabaikan)")
                    .arg(impl_->lastRonaLayers)
                    .arg(impl_->lastRonaColumns);
    }
    return text;
}

void ResolumeLink::requestTopology() { impl_->requestTopology(); }

void ResolumeLink::applyState(const ResolumeLinkState& state) { impl_->applyState(state); }

} // namespace rona::platform
