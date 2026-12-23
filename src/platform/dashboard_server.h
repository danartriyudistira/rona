#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <QObject>
#include <QString>

#include <nlohmann/json.hpp>

namespace rona::platform {

/// Small localhost-only HTTP server for the browser-based Dashboard Editor.
/// GET  /                 editor assets (index.html, styles.css, app.js)
/// GET  /api/state        dashboard config + clip/target catalog + MIDI devices + live state
/// POST /api/dashboard    validate & apply a DashboardConfig JSON to the live project
/// POST /api/learn        begin MIDI learn for { "control_id": <id> }
/// The server binds an ephemeral port on 127.0.0.1 and is only started on demand.
class DashboardServer : public QObject {
public:
    using StateProvider = std::function<nlohmann::json()>;
    using ApplyHandler = std::function<bool(const nlohmann::json& config, std::string* error)>;
    using LearnHandler = std::function<void(uint64_t controlId, int cellIndex)>;

    explicit DashboardServer(QObject* parent = nullptr);
    ~DashboardServer() override;

    void setStateProvider(StateProvider provider) { stateProvider_ = std::move(provider); }
    void setApplyHandler(ApplyHandler handler) { applyHandler_ = std::move(handler); }
    void setLearnHandler(LearnHandler handler) { learnHandler_ = std::move(handler); }

    bool start(QString* error = nullptr);
    void stop();
    bool running() const;
    /// Base editor URL, empty until started.
    QString url() const { return url_; }

private:
    StateProvider stateProvider_;
    ApplyHandler applyHandler_;
    LearnHandler learnHandler_;
    class Impl;
    Impl* impl_ = nullptr;
    QString url_;
};

} // namespace rona::platform
