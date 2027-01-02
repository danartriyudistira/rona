#include "rona/platform/update_checker.h"

#include <QByteArray>
#include <QFileInfo>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <nlohmann/json.hpp>

namespace rona {
namespace {

constexpr const char* kDefaultRepo = "danartriyudistira/rona";
constexpr const char* kDefaultApiBase = "https://api.github.com";
constexpr int kQtProbeTimeoutMs = 600;
constexpr int kQtProbeTimeoutNoCurlMs = 5000;
constexpr int kCurlTimeoutMs = 6500;
constexpr int kOverallTimeoutMs = 6500;

QString firstLine(const QString& text) {
    QString line = text.trimmed();
    const int newline = line.indexOf(QLatin1Char('\n'));
    if (newline >= 0) line.truncate(newline);
    return line.trimmed();
}

QString jsonString(const nlohmann::json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    return QString::fromStdString(it->get<std::string>());
}

QString sha7(const QString& sha) {
    if (sha.size() <= 7) return sha;
    return sha.left(7);
}

/// Branch the update checker follows. Windows tracks the default branch (`main`); the
/// macOS branch is built from `macos` (merge commits land there), so comparing against
/// `main` would always report an update even when the merge already contains it.
QString updateBranch() {
    QString branch = qEnvironmentVariable("RONA_UPDATE_BRANCH").trimmed();
#if defined(RONA_UPDATE_BRANCH)
    if (branch.isEmpty()) branch = QStringLiteral(RONA_UPDATE_BRANCH);
#endif
    return branch;
}

/// Parses "v0.2.1" / "0.2.1" (ignoring any -suffix) into numeric components.
QList<int> versionParts(QString text) {
    text = text.trimmed();
    if (text.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) text.remove(0, 1);
    const int dash = text.indexOf(QLatin1Char('-'));
    if (dash >= 0) text.truncate(dash);
    QList<int> parts;
    const QStringList chunks = text.split(QLatin1Char('.'));
    if (chunks.isEmpty() || chunks.first().isEmpty()) return parts;
    for (const QString& chunk : chunks) {
        bool ok = false;
        const int value = chunk.toInt(&ok);
        if (!ok || value < 0) return {};
        parts.push_back(value);
    }
    return parts;
}

/// Semantic comparison: returns -1 when a < b, 0 equal, +1 when a > b. Invalid versions
/// compare as 0 so callers can decide to fall back to the commit check.
int compareVersions(const QString& a, const QString& b) {
    QList<int> pa = versionParts(a);
    QList<int> pb = versionParts(b);
    if (pa.isEmpty() || pb.isEmpty()) return 0;
    while (pa.size() < 3) pa.push_back(0);
    while (pb.size() < 3) pb.push_back(0);
    for (int i = 0; i < 3; ++i) {
        if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    }
    return 0;
}

bool assetIsPlatformPackage(const QString& name) {
#if defined(_WIN32)
    // Windows releases ship an Inno Setup installer; legacy releases used a portable ZIP.
    return name.endsWith(QStringLiteral("-win64-setup.exe"), Qt::CaseInsensitive) ||
           name.endsWith(QStringLiteral("-win64.zip"), Qt::CaseInsensitive);
#else
    return name.endsWith(QStringLiteral("-macos-arm64.zip"), Qt::CaseInsensitive);
#endif
}

QString preferredPlatformAssetName(const QString& tag) {
#if defined(_WIN32)
    return QStringLiteral("Rona-%1-win64-setup.exe").arg(tag);
#else
    return QStringLiteral("Rona-%1-macos-arm64.zip").arg(tag);
#endif
}

} // namespace

UpdateChecker::UpdateChecker(QObject* parent) : QObject(parent) {
    qRegisterMetaType<rona::UpdateInfo>();
    network_ = new QNetworkAccessManager(this);
    timeout_ = new QTimer(this);
    timeout_->setSingleShot(true);
    connect(timeout_, &QTimer::timeout, this, [this] {
        if (!active_) return;
        fail(QStringLiteral("Waktu permintaan ke GitHub habis."));
    });

    apiBase_ = qEnvironmentVariable("RONA_UPDATE_API_BASE").trimmed();
    while (apiBase_.endsWith(QLatin1Char('/'))) apiBase_.chop(1);
    if (apiBase_.isEmpty()) apiBase_ = QString::fromLatin1(kDefaultApiBase);
    slug_ = repositorySlug();
    // The Qt socket gets a short probe when curl is available to take over; without curl
    // it gets the full transfer timeout.
    probeTimeoutMs_ = curlExecutable().isEmpty() ? kQtProbeTimeoutNoCurlMs : kQtProbeTimeoutMs;
}

UpdateChecker::~UpdateChecker() {
    abort();
}

QString UpdateChecker::currentVersion() {
    const QString override = qEnvironmentVariable("RONA_UPDATE_CURRENT_VERSION").trimmed();
    if (!override.isEmpty()) return override;
#if defined(RONA_VERSION)
    return QString::fromLatin1(RONA_VERSION);
#else
    return QStringLiteral("0.2.15");
#endif
}

QString UpdateChecker::buildCommit() {
#if defined(RONA_GIT_COMMIT)
    const QString value = QString::fromLatin1(RONA_GIT_COMMIT).trimmed();
    return value.isEmpty() ? QStringLiteral("unknown") : value;
#else
    return QStringLiteral("unknown");
#endif
}

QString UpdateChecker::repositorySlug() {
    const QString override = qEnvironmentVariable("RONA_UPDATE_REPO").trimmed();
    if (!override.isEmpty() && override.contains(QLatin1Char('/')) && !override.contains(' '))
        return override;
    return QString::fromLatin1(kDefaultRepo);
}

QString UpdateChecker::repositoryUrl() {
    return QStringLiteral("https://github.com/") + repositorySlug();
}

QString UpdateChecker::curlExecutable() {
    if (qEnvironmentVariableIsSet("RONA_UPDATE_NO_CURL")) return {};
    QString path = QStandardPaths::findExecutable(QStringLiteral("curl"));
    if (path.isEmpty()) {
        const QString systemRoot = qEnvironmentVariable("SystemRoot");
        if (!systemRoot.isEmpty()) {
            const QString candidate = systemRoot + QStringLiteral("/System32/curl.exe");
            if (QFileInfo::exists(candidate)) path = candidate;
        }
    }
    return path;
}

void UpdateChecker::killTransports() {
    if (reply_) {
        QNetworkReply* r = reply_;
        reply_.clear();
        r->disconnect(this);
        r->abort();
        r->deleteLater();
    }
    auto killProcess = [](QPointer<QProcess> pointer) {
        if (!pointer) return;
        QProcess* process = pointer;
        process->disconnect();
        if (process->state() != QProcess::NotRunning) process->kill();
        process->deleteLater();
    };
    if (curlProcess_) {
        QProcess* p = curlProcess_;
        curlProcess_.clear();
        killProcess(p);
    }
}

void UpdateChecker::abort() {
    ++generation_;
    active_ = false;
    if (timeout_) timeout_->stop();
    killTransports();
}

void UpdateChecker::extendDeadline(int ms) {
    if (active_ && timeout_) timeout_->start(std::max(1, ms));
}

void UpdateChecker::check() {
    if (active_) return;
    killTransports();

    ++generation_;
    active_ = true;

    info_ = {};
    info_.currentVersion = currentVersion();
    info_.buildCommit = buildCommit();
    info_.state = UpdateInfo::State::Checking;
    emit infoChanged(info_);

    timeout_->start(kOverallTimeoutMs);

    // Public repository: anonymous request works without credentials.
    requestLatestRelease();
}

QNetworkRequest UpdateChecker::makeRequest(const QString& path) const {
    QNetworkRequest request(QUrl(apiBase_ + path));
    request.setRawHeader("User-Agent",
                         "Rona-AV-Sequencer/" + currentVersion().toLatin1());
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setTransferTimeout(probeTimeoutMs_);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    return request;
}

QNetworkReply* UpdateChecker::get(const QString& path) {
    if (reply_) {
        QNetworkReply* old = reply_;
        reply_.clear();
        old->disconnect(this);
        old->abort();
        old->deleteLater();
    }
    QNetworkReply* reply = network_->get(makeRequest(path));
    reply_ = reply;
    return reply;
}

void UpdateChecker::requestLatestRelease() {
    requestKind_ = 1;
    const QString path = QStringLiteral("/repos/%1/releases?per_page=20").arg(slug_);
    if (preferCurl_ && !curlExecutable().isEmpty()) {
        tryCurlFallback(path);
        return;
    }
    const int generation = generation_;
    QNetworkReply* reply = get(path);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, path, generation] {
                if (reply_ == reply) reply_.clear();
                reply->deleteLater();
                if (!active_ || generation != generation_) return;
                const QVariant statusAttribute =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                const int status = statusAttribute.isValid() ? statusAttribute.toInt() : 0;
                const QByteArray body = reply->isOpen() ? reply->readAll() : QByteArray();
                if (status == 0) {
                    preferCurl_ = true;
                    if (!curlExecutable().isEmpty()) {
                        tryCurlFallback(path);
                        return;
                    }
                    onResponse(0, {});
                    return;
                }
                onResponse(status, body);
            });
}

void UpdateChecker::requestLatestCommit() {
    requestKind_ = 2;
    QString path = QStringLiteral("/repos/%1/commits?per_page=1").arg(slug_);
    if (const QString branch = updateBranch(); !branch.isEmpty()) {
        path += QStringLiteral("&sha=") + QString::fromLatin1(QUrl::toPercentEncoding(branch));
    }

    if (preferCurl_ && !curlExecutable().isEmpty()) {
        tryCurlFallback(path);
        return;
    }

    const int generation = generation_;
    QNetworkReply* reply = get(path);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, path, generation] {
                if (reply_ == reply) reply_.clear();
                reply->deleteLater();
                if (!active_ || generation != generation_) return;

                const QVariant statusAttribute =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                const int status = statusAttribute.isValid() ? statusAttribute.toInt() : 0;
                // A transfer timeout/abort closes the reply's QIODevice; reading it then
                // logs "QIODevice::read: device not open". Only read an open reply.
                const QByteArray body = reply->isOpen() ? reply->readAll() : QByteArray();

                // Transport-level failure: the Qt socket could not reach GitHub at all.
                // Remember that and retry through curl if available.
                if (status == 0) {
                    preferCurl_ = true;
                    if (!curlExecutable().isEmpty()) {
                        tryCurlFallback(path);
                        return;
                    }
                    onResponse(0, {});
                    return;
                }
                onResponse(status, body);
            });
}

void UpdateChecker::tryCurlFallback(const QString& path) {
    const QString curl = curlExecutable();
    if (curl.isEmpty()) {
        onResponse(0, {});
        return;
    }
    if (curlProcess_) {
        QProcess* old = curlProcess_;
        curlProcess_.clear();
        old->disconnect();
        if (old->state() != QProcess::NotRunning) old->kill();
        old->deleteLater();
    }

    const QUrl url(apiBase_ + path);
    const QStringList args = {
        QStringLiteral("-sS"),
        QStringLiteral("-L"),
        QStringLiteral("--connect-timeout"),
        QStringLiteral("4"),
        QStringLiteral("--max-time"),
        QStringLiteral("7"),
        QStringLiteral("-A"),
        QStringLiteral("Rona-AV-Sequencer/") + currentVersion(),
        QStringLiteral("-H"),
        QStringLiteral("Accept: application/vnd.github+json"),
        QStringLiteral("-H"),
        QStringLiteral("X-GitHub-Api-Version: 2022-11-28"),
        QStringLiteral("-w"),
        QStringLiteral("\n%{http_code}"),
        url.toString(),
    };
    const QStringList finalArgs = args;

    auto* process = new QProcess(this);
    curlProcess_ = process;
    process->setStandardErrorFile(QProcess::nullDevice());
    const int generation = generation_;

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus exitStatus) {
                const QByteArray output = process->readAllStandardOutput();
                if (curlProcess_ == process) curlProcess_.clear();
                process->deleteLater();
                if (!active_ || generation != generation_) return;

                int status = 0;
                QByteArray body = output;
                const int split = output.lastIndexOf('\n');
                if (split >= 0) {
                    status = output.mid(split + 1).trimmed().toInt();
                    body = output.left(split);
                }
                if (exitStatus != QProcess::NormalExit || (exitCode != 0 && status == 0))
                    status = 0;
                onResponse(status, body);
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, generation](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart) return;
                process->disconnect(this);
                if (curlProcess_ == process) curlProcess_.clear();
                process->deleteLater();
                if (!active_ || generation != generation_) return;
                onResponse(0, {});
            });
    auto* killer = new QTimer(process);
    killer->setSingleShot(true);
    connect(killer, &QTimer::timeout, process, [process] {
        if (process->state() != QProcess::NotRunning) process->kill();
    });
    killer->start(kCurlTimeoutMs);

    process->start(curl, finalArgs);
}

void UpdateChecker::onResponse(int status, const QByteArray& body) {
    if (!active_) return;
    if (requestKind_ == 1)
        onReleaseResponse(status, body);
    else
        onCommitResponse(status, body);
}

void UpdateChecker::onReleaseResponse(int status, const QByteArray& body) {
    if (!active_) return;
    if (status == 404) {
        // Repositories without any GitHub release fall back to the legacy commit check.
        requestLatestCommit();
        return;
    }
    if (status < 200 || status >= 300) {
        if (status == 0)
            fail(QStringLiteral("Tidak dapat terhubung ke GitHub (offline atau jaringan diblokir)."));
        else
            failForStatus(status);
        return;
    }
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(body.constData(), body.constData() + body.size());
    } catch (...) {
        fail(QStringLiteral("Respons rilis GitHub tidak dapat dibaca."));
        return;
    }
    if (!root.is_array()) {
        fail(QStringLiteral("Respons rilis GitHub tidak dapat dibaca."));
        return;
    }
    nlohmann::json best;
    QString bestVersion;
    for (const auto& release : root) {
        if (!release.is_object()) continue;
        const auto draft = release.find("draft");
        if (draft != release.end() && draft->is_boolean() && draft->get<bool>()) continue;
        const QString tag = jsonString(release, "tag_name").trimmed();
        const QList<int> parts = versionParts(tag);
        if (parts.isEmpty()) continue;
        QString version = tag;
        if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) version.remove(0, 1);
        // Package manifests (Info.plist / rona.exe version resource) carry the numeric
        // version; drop a pre-release suffix so e.g. tag v0.2.5-beta matches package 0.2.5.
        const int dash = version.indexOf(QLatin1Char('-'));
        if (dash >= 0) version.truncate(dash);
        if (bestVersion.isEmpty() || compareVersions(version, bestVersion) > 0) {
            best = release;
            bestVersion = version;
        }
    }
    if (best.is_null() || bestVersion.isEmpty()) {
        requestLatestCommit();
        return;
    }

    const QString tag = jsonString(best, "tag_name").trimmed();
    const QString name = jsonString(best, "name").trimmed();
    const QString htmlUrl = jsonString(best, "html_url").trimmed();
    info_.fromRelease = true;
    info_.releaseTag = tag;
    info_.releaseVersion = bestVersion;
    info_.releaseUrl = htmlUrl.isEmpty() ? repositoryUrl() : htmlUrl;
    info_.releaseNotes = jsonString(best, "body");
    info_.publishedAt = jsonString(best, "published_at").trimmed();
    const auto pre = best.find("prerelease");
    info_.prerelease = pre != best.end() && pre->is_boolean() && pre->get<bool>();
    info_.latestVersion = bestVersion;
    info_.title = name.isEmpty() ? QStringLiteral("RONA %1").arg(tag) : name;
    info_.url = info_.releaseUrl;
    info_.commit.clear();
    info_.assetName.clear();
    info_.assetUrl.clear();
    info_.sha256Url.clear();
    info_.assetSize = 0;

    if (const auto assets = best.find("assets");
        assets != best.end() && assets->is_array()) {
        const QString preferredName = preferredPlatformAssetName(tag);
        auto considerAsset = [&](const nlohmann::json& asset) {
            const QString aname = jsonString(asset, "name");
            info_.assetName = aname;
            info_.assetUrl = jsonString(asset, "browser_download_url");
            const auto size = asset.find("size");
            info_.assetSize = size != asset.end() && size->is_number() ? size->get<qint64>() : 0;
        };
        for (const auto& asset : *assets) {
            if (!asset.is_object()) continue;
            if (jsonString(asset, "name") == preferredName) {
                considerAsset(asset);
                break;
            }
        }
        if (info_.assetUrl.isEmpty()) {
            for (const auto& asset : *assets) {
                if (!asset.is_object()) continue;
                if (assetIsPlatformPackage(jsonString(asset, "name"))) {
                    considerAsset(asset);
                    break;
                }
            }
        }
        if (!info_.assetName.isEmpty()) {
            for (const auto& asset : *assets) {
                if (!asset.is_object()) continue;
                if (jsonString(asset, "name") == info_.assetName + QStringLiteral(".sha256")) {
                    info_.sha256Url = jsonString(asset, "browser_download_url");
                    break;
                }
            }
        }
    }

    if (compareVersions(bestVersion, currentVersion()) > 0) {
        info_.state = UpdateInfo::State::UpdateAvailable;
        info_.message = QStringLiteral("Versi %1 tersedia di GitHub Releases.").arg(tag);
        if (info_.assetUrl.isEmpty()) {
            info_.message +=
                QStringLiteral(" Paket update untuk platform ini belum tersedia untuk rilis ini.");
        }
    } else {
        info_.state = UpdateInfo::State::UpToDate;
        info_.message = QStringLiteral("RONA v%1 adalah versi terbaru.").arg(currentVersion());
    }
    finish(info_);
}

void UpdateChecker::onCommitResponse(int status, const QByteArray& body) {
    if (!active_) return;

    if (status >= 200 && status < 300) {
        nlohmann::json root;
        try {
            root = nlohmann::json::parse(body.constData(), body.constData() + body.size());
        } catch (...) {
            fail(QStringLiteral("Respons GitHub tidak dapat dibaca."));
            return;
        }
        if (!root.is_array() || root.empty() || !root.front().is_object()) {
            fail(QStringLiteral("Repositori GitHub tidak memiliki commit yang dapat dibaca."));
            return;
        }
        const auto& first = root.front();
        const QString sha = jsonString(first, "sha").trimmed();
        const QString htmlUrl = jsonString(first, "html_url").trimmed();
        QString message;
        QString date;
        if (first.contains("commit") && first["commit"].is_object()) {
            const auto& commit = first["commit"];
            message = jsonString(commit, "message");
            if (commit.contains("committer") && commit["committer"].is_object())
                date = jsonString(commit["committer"], "date").trimmed();
        }
        const QString shortSha = sha7(sha);
        const QString subject = firstLine(message);

        info_.latestVersion = shortSha;
        info_.commit = shortSha;
        info_.title = subject;
        info_.url = htmlUrl.isEmpty() ? repositoryUrl() : htmlUrl;
        info_.publishedAt = date;

        const QString build = buildCommit();
        const bool buildKnown =
            !build.isEmpty() && build.compare(QStringLiteral("unknown"), Qt::CaseInsensitive) != 0;
        const QString branch = updateBranch();
        const QString branchLabel = branch.isEmpty() ? QStringLiteral("utama") : branch;
        if (buildKnown && !sha.startsWith(build, Qt::CaseInsensitive)) {
            info_.state = UpdateInfo::State::UpdateAvailable;
            info_.message = QStringLiteral("Ada commit lebih baru di branch %1 GitHub.").arg(branchLabel);
        } else {
            info_.state = UpdateInfo::State::UpToDate;
            info_.message = QStringLiteral("Sudah sinkron dengan branch %1 GitHub.").arg(branchLabel);
        }
        finish(info_);
        return;
    }

    if (status == 0) {
        fail(QStringLiteral("Tidak dapat terhubung ke GitHub (offline atau jaringan diblokir)."));
        return;
    }
    failForStatus(status);
}

void UpdateChecker::failForStatus(int httpStatus) {
    if (httpStatus == 401) {
        fail(QStringLiteral("Permintaan ke GitHub ditolak (401)."));
    } else if (httpStatus == 403) {
        fail(QStringLiteral("Akses GitHub ditolak atau batas permintaan API tercapai (403)."));
    } else if (httpStatus == 404) {
        fail(QStringLiteral("Repositori GitHub tidak ditemukan atau tidak dapat diakses (404)."));
    } else if (httpStatus >= 500) {
        fail(QStringLiteral("Server GitHub sedang bermasalah (HTTP %1).").arg(httpStatus));
    } else {
        fail(QStringLiteral("Permintaan update gagal (HTTP %1).").arg(httpStatus));
    }
}

void UpdateChecker::fail(const QString& message) {
    if (!active_) return;
    info_.state = UpdateInfo::State::Unavailable;
    info_.message = message;
    info_.url = repositoryUrl();
    finish(info_);
}

void UpdateChecker::finish(UpdateInfo info) {
    ++generation_;
    active_ = false;
    if (timeout_) timeout_->stop();
    killTransports();
    info_ = std::move(info);
    info_.currentVersion = currentVersion();
    info_.buildCommit = buildCommit();
    emit infoChanged(info_);
}

} // namespace rona
