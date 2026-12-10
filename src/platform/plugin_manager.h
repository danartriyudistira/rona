#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;
class QFile;

namespace rona {

/// One entry in the built-in plugin catalogue. Rona ships the catalogue, not the binary:
/// enabling a plugin downloads the publisher's archive into `<app>/plugins/<id>`.
struct PluginCatalogEntry {
    QString id;
    QString name;
    QString version;
    QString publisher;
    QString license;
    QString pageUrl;
    QString downloadUrl;
    QString sha256;
    qint64 archiveBytes = 0;
    QString executable; ///< expected file name inside the plugin folder
    QString description;
};

/// Machine-local plugin installation + enable state. The executable flag lives in
/// preferences.json; this class owns the folder layout and the downloader.
class PluginManager : public QObject {
    Q_OBJECT
public:
    static PluginManager& instance();

    const std::vector<PluginCatalogEntry>& catalog() const { return catalog_; }
    const PluginCatalogEntry* find(const QString& id) const;

    QString rootDir() const;
    QString pluginDir(const QString& id) const;
    /// Short extraction folder on the same drive as the app. Cables ships paths close to
    /// the Windows MAX_PATH limit, so unpacking directly into a deep install path fails.
    QString stagingDir(const QString& id) const;
    /// Empty when the plugin is not installed or its executable is missing.
    QString executablePath(const QString& id) const;
    bool isInstalled(const QString& id) const;
    bool isEnabled(const QString& id) const;
    void setEnabled(const QString& id, bool enabled);

    bool wasReminded(const QString& id) const;
    void markReminded(const QString& id);

    /// Copies a plugin that the installer dropped into `<app>/installer/plugins/<id>`.
    /// This is the offline path: when it succeeds no download is needed.
    bool installFromBundled(const QString& id, QString* error);

    /// Downloads the catalogue archive, verifies its SHA-256, extracts it into the plugin
    /// folder and enables the plugin. Callbacks run on the UI thread.
    void downloadAndInstall(const QString& id,
                            std::function<void(qint64, qint64)> progress,
                            std::function<void(bool, const QString&)> finished);
    void cancelDownload();
    bool downloadInProgress() const { return reply_ != nullptr; }

signals:
    void pluginsChanged();

private:
    explicit PluginManager(QObject* parent = nullptr);

    bool extractArchive(const QString& archivePath, const QString& targetDir,
                        QString* error);
    bool writeManifest(const PluginCatalogEntry& entry, const QString& dir);
    bool moveIntoPlace(const QString& temporary, const QString& target, QString* error);
    void finishDownload(bool ok, const QString& error);

    std::vector<PluginCatalogEntry> catalog_;
    QNetworkAccessManager* network_ = nullptr;
    QNetworkReply* reply_ = nullptr;
    QString pendingId_;
    QString pendingArchive_;
    QFile* downloadFile_ = nullptr;
    std::function<void(qint64, qint64)> progressCallback_;
    std::function<void(bool, const QString&)> finishedCallback_;
};

} // namespace rona
