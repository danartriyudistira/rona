#pragma once

#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

namespace rona::platform {

struct ResolumeLinkConfig {
    QString host = QStringLiteral("127.0.0.1"); ///< same machine or LAN IP/hostname
    int oscPort = 7000;                          ///< Resolume OSC input port
    int webPort = 8080;                          ///< Resolume REST/Web API port (topology read)
    int fallbackLayers = 16;                     ///< fixed grid fallback when Web API is off
    int fallbackColumns = 16;
    bool linkTriggers = true;
    bool linkBpm = true;
    bool clearUnused = true;
    bool takeOverOnConnect = true;
};

/// Snapshot of RONA's live composition state, mirrored one-way to Resolume.
struct ResolumeLinkState {
    int layerCount = 0;
    int columnCount = 0;
    float bpm = 120.0f;
    /// Active column per layer (0-based, -1 = no active clip). `generation` changes on every
    /// (re)trigger so retriggering the same cell sends another connect.
    std::vector<int> activeColumn;
    std::vector<uint64_t> generation;
};

/// One-way RONA (master) -> Resolume (slave) controller.
///
/// Uses OSC UDP for low-latency trigger/clear/BPM commands and Resolume's local REST API only
/// to detect the fixed composition grid capacity. All work happens on the Qt UI thread via
/// non-blocking sockets; the audio/render threads are never touched.
class ResolumeLink : public QObject {
    Q_OBJECT

public:
    explicit ResolumeLink(QObject* parent = nullptr);
    ~ResolumeLink() override;

    void setConfig(const ResolumeLinkConfig& config);
    const ResolumeLinkConfig& config() const;
    void setEnabled(bool enabled);
    bool enabled() const;
    bool topologyDetected() const;
    int detectedLayers() const;
    int detectedColumns() const;
    int capacityLayers() const;
    int capacityColumns() const;
    QString hostAddressError() const;
    QString statusText() const;

    /// Re-probe Resolume's composition topology through the Web API.
    void requestTopology();

    /// Mirrors the latest RONA snapshot. Sends only changed commands (delta).
    void applyState(const ResolumeLinkState& state);

signals:
    void statusChanged();
    void topologyChanged();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rona::platform
