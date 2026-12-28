#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>

#include "rona/platform/update_checker.h"

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace rona {

/// Phase 2 in-app updater (macOS + Windows): downloads the release ZIP + .sha256, verifies
/// SHA-256, extracts the package, validates its platform contents/version, then swaps the
/// installed app through a detached helper script and relaunches (with rollback on failure).
/// Settings/projects/cache live outside the app folder/bundle, so no reinstall and no user
/// data migration is needed.
class UpdateInstaller : public QObject {
    Q_OBJECT
public:
    explicit UpdateInstaller(QObject* parent = nullptr);
    ~UpdateInstaller() override;

    void start(const UpdateInfo& info);
    void cancel();
    bool working() const { return working_; }
    bool ready() const { return ready_; }
    bool wasCancelled() const { return cancelled_; }
    QString stagedAppPath() const { return stagedAppPath_; }
    /// Launches the detached swap+relaunch helper. Returns true when the caller should
    /// quit the current process immediately. On failure fills `error`.
    bool installAndRestart(QString* error = nullptr);

    static QString sha256OfFile(const QString& path, bool* ok = nullptr);

signals:
    void progress(int percent, const QString& message);
    void finished(bool ok, const QString& message);

private:
    void beginChecksumDownload();
    void beginZipDownload();
    void onChecksumFinished();
    void onZipFinished();
    void extractAndVerify();
    void fail(const QString& message);
    void succeed(const QString& message);
    void cleanupStaging();
    QString currentAppBundlePath() const;

    QNetworkAccessManager* network_ = nullptr;
    QPointer<QNetworkReply> reply_;
    QFile* file_ = nullptr;
    UpdateInfo info_;
    QString appBundlePath_;
    QString stagingRoot_;
    QString stagedAppPath_;
    QString backupPath_;
    QString scriptPath_;
    QString zipPath_;
    QString expectedSha_;
    bool working_ = false;
    bool ready_ = false;
    bool cancelled_ = false;
    bool handedOff_ = false;
    qint64 downloadTotal_ = 0;
    qint64 downloadReceived_ = 0;
};

} // namespace rona
