#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QNetworkReply;
class QProcess;
class QTimer;

namespace rona {

/// Result of the GitHub update check shown on the splash screen.
struct UpdateInfo {
    enum class State { Idle, Checking, UpToDate, UpdateAvailable, Unavailable };

    State state = State::Idle;
    QString currentVersion;   // e.g. "0.1.0"
    QString buildCommit;      // short git sha baked in at configure time, or "unknown"
    QString latestVersion;    // short commit sha (or anything else the card wants to label)
    QString title;            // latest commit subject
    QString url;              // page to open on GitHub (commit page, or the repo)
    QString message;          // explanation (reason when unavailable, or sync note)
    QString commit;           // short sha of the latest commit on main (commit fallback)
    QString publishedAt;      // ISO-8601 snapshot timestamp from GitHub, when known

    // --- GitHub Releases metadata (Phase 1/2 in-app updater) ---
    bool fromRelease = false;
    bool prerelease = false;
    QString releaseTag;       // e.g. "v0.2.2"
    QString releaseVersion;   // e.g. "0.2.2"
    QString releaseUrl;       // GitHub release HTML page
    QString releaseNotes;     // release body markdown
    QString assetName;        // e.g. "Rona-v0.2.2-macos-arm64.zip"
    QString assetUrl;         // browser_download_url of the platform ZIP
    QString sha256Url;        // browser_download_url of the .sha256 asset
    QString sha256;           // expected hash when already known (manifest/tests)
    qint64 assetSize = 0;
};

/// Asynchronous update checker backed by the GitHub REST API.
///
/// RONA has no tagged releases yet, so the single source of truth is the latest commit
/// on the default branch:
///   GET /repos/{owner}/{repo}/commits?per_page=1
/// The commit is compared with the commit hash baked into the binary at configure time
/// (RONA_GIT_COMMIT) to decide between "up to date" and "update available".
///
/// Transport: QNetworkAccessManager gets a short probe; if the Qt socket cannot connect
/// (for example on machines where IPv6 to GitHub hangs) the request transparently falls
/// back to the system `curl.exe`, which handles IPv4 fallback and TLS on its own.
///
/// The repository is public, so update checks use anonymous GitHub API requests only.
class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(QObject* parent = nullptr);
    ~UpdateChecker() override;

    /// Starts an asynchronous check. Repeated calls while a check is running are ignored.
    void check();
    void abort();

    /// Restarts the overall watchdog. Call when the event loop was blocked (app startup)
    /// so startup time does not eat into the network budget.
    void extendDeadline(int ms);

    static QString currentVersion();
    static QString buildCommit();
    static QString repositorySlug();
    static QString repositoryUrl();

signals:
    void infoChanged(const rona::UpdateInfo& info);

private:
    void requestLatestRelease();
    void requestLatestCommit();
    void onResponse(int status, const QByteArray& body);
    void onReleaseResponse(int status, const QByteArray& body);
    void onCommitResponse(int status, const QByteArray& body);
    void tryCurlFallback(const QString& path);
    void failForStatus(int httpStatus);
    void fail(const QString& message);
    void killTransports();
    void finish(UpdateInfo info);

    QNetworkReply* get(const QString& path);
    QNetworkRequest makeRequest(const QString& path) const;
    static QString curlExecutable();

    QNetworkAccessManager* network_ = nullptr;
    QPointer<QNetworkReply> reply_;
    QPointer<QProcess> curlProcess_;
    QTimer* timeout_ = nullptr;
    QString apiBase_;
    QString slug_;
    UpdateInfo info_;
    bool active_ = false;
    bool preferCurl_ = false;
    int probeTimeoutMs_ = 1600;
    int generation_ = 0;
    int requestKind_ = 0; // 1 = releases, 2 = commit fallback
};

} // namespace rona

Q_DECLARE_METATYPE(rona::UpdateInfo)
