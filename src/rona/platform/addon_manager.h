#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "rona/domain/addon_catalog.h"

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace rona::platform {

/// Blender-style per-user add-on manager: downloads the platform artifact from the bundled
/// catalog, verifies size + SHA-256, extracts it into the RONA-managed addons folder and
/// records state in addons.json. No system installer / admin prompt is involved.
class AddonManager : public QObject {
    Q_OBJECT
public:
    struct ViewState {
        QString id;
        QString name;
        QString version;
        QString author;
        QString description;
        QString homepage;
        QString license;
        QString assetFile;
        QString platform;
        QString archiveKind;
        QString kind;
        QString statusText;
        QString installedVersion;
        QString installedPath;
        QString executablePath;
        QString error;
        qint64 assetSize = 0;
        bool assetAvailable = false;
        bool installed = false;
        bool enabled = true;
        bool local = false;
        bool executableFound = false;
        bool busy = false;
        bool downloading = false;
        int progress = 0;
    };

    explicit AddonManager(QObject* parent = nullptr);
    ~AddonManager() override;

    /// Loads catalog from resources/addons/catalog.json (RONA_ADDONS_CATALOG overrides for
    /// tests) and addon state from <settingsDir>/addons.json.
    void loadCatalog();
    void reloadState();

    std::vector<ViewState> entries() const;
    ViewState entry(const QString& id) const;

    /// True while a download / verify / extract job is running (only one at a time).
    bool busy() const { return !activeId_.isEmpty(); }

    /// Starts async download + verify + extract + install. Only one job runs at a time.
    void install(const QString& id);
    /// Installs a local .zip add-on (Blender-style "Install from ZIP"); parses the
    /// rona-addon.json manifest inside the archive, validates paths/size, extracts into
    /// <settingsDir>/addons/<id>/<version>/ and registers its declarative visual source
    /// nodes when enabled. Synchronous; returns false and fills error on failure.
    bool installLocalZip(const QString& zipPath, QString* error = nullptr);
    /// Enable/disable an installed add-on (runtime-only for declarative contributions;
    /// state persisted in addons.json).
    bool setEnabled(const QString& id, bool enabled);
    bool isEnabled(const QString& id) const;
    void cancel(const QString& id);
    /// Removes the RONA-managed add-on folder and state entry.
    void uninstall(const QString& id);
    /// Launches the installed add-on executable/app (if any).
    void openAddon(const QString& id);

    QString addonsRoot() const;
    QString stateFilePath() const;

signals:
    void changed(const QString& id);
    void progress(const QString& id, int percent, const QString& message);

private:
    struct StateEntry {
        std::string version;
        std::string directory;  ///< relative to addonsRoot (e.g. "p0rt4l/3.1")
        std::string executable; ///< relative to the version directory (optional)
        std::string installedAt;
        std::string source;
        std::string hash;
        std::string name;
        std::string description;
        std::string author;
        std::string license;
        std::string homepage;
        std::string kind;
        bool local = false;
        bool enabled = true;
    };

    const core::AddonEntry* findEntry(const std::string& id) const;
    ViewState buildView(const core::AddonEntry& entry) const;
    ViewState buildLocalView(const std::string& id, const StateEntry& state) const;
    void syncAddonVisualSources();
    void loadState();
    bool saveState() const;
    void setFailure(const QString& id, const QString& message);
    void beginDownload();
    void onDownloadFinished();
    void afterDownloadSucceeded();
    void verifyAndInstall();
    bool verifyChecksum(const QString& path, const core::AddonAsset& asset, QString* error) const;
    bool validateArchive(const QString& path, const core::AddonAsset& asset, QString* error) const;
    bool extractArchive(const QString& archive, const QString& destination,
                        const core::AddonAsset& asset, QString* error) const;
    QString findExecutable(const QString& directory) const;
    void cleanupActive();
    QString absoluteInstalledDir(const StateEntry& state) const;
    QString absoluteExecutablePath(const StateEntry& state) const;

    core::AddonCatalog catalog_;
    std::map<std::string, StateEntry> states_;
    std::map<std::string, QString> errors_;
    std::map<std::string, QString> progressMessages_;
    QString catalogError_;
    QNetworkAccessManager* network_ = nullptr;

    // Single active install job.
    QString activeId_;
    core::AddonAsset activeAsset_;
    QString activeTempPath_;
    QString activeStagingDir_;
    QString activeFinalDir_;
    QPointer<QNetworkReply> reply_;
    QFile* file_ = nullptr;
    qint64 received_ = 0;
    bool cancelled_ = false;
    bool localDownload_ = false;
    QString pendingError_;
};

} // namespace rona::platform
