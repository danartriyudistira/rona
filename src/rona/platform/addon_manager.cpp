#include "rona/platform/addon_manager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <set>

#include <nlohmann/json.hpp>

#include <miniz.h>

#include "nodes/core/node_registry.h"
#include "rona/platform/paths.h"

namespace rona::platform {
namespace {

using json = nlohmann::json;

bool looksLikeHtmlError(const QByteArray& data) {
    const QByteArray head = data.left(64).trimmed().toLower();
    return head.startsWith("<!doctype html") || head.startsWith("<html");
}

/// Rejects traversal, absolute paths, drive letters and Windows-reserved segments before a
/// zip is handed to the system extractor.
bool safeArchiveEntryPath(const QString& raw, QString* relativeOut) {
    QString name = raw;
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (name.isEmpty() || name.startsWith(QLatin1Char('/'))) return false;
    if (name.size() >= 2 && name.at(1) == QLatin1Char(':')) return false;
    const QStringList parts = name.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) return false;
    static const QStringList reserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9")};
    QStringList clean;
    for (const QString& part : parts) {
        if (part == QStringLiteral(".")) continue;
        if (part == QStringLiteral("..")) return false;
        if (part.contains(QLatin1Char(':')) || part.contains(QChar(0))) return false;
        if (part.endsWith(QLatin1Char(' ')) || part.endsWith(QLatin1Char('.'))) return false;
        QString base = part;
        const int dot = base.indexOf(QLatin1Char('.'));
        if (dot >= 0) base.truncate(dot);
        if (reserved.contains(base.toUpper())) return false;
        clean.append(part);
    }
    if (clean.isEmpty()) return false;
    if (relativeOut) *relativeOut = clean.join(QLatin1Char('/'));
    return true;
}

struct ParsedAddonManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string kind = "addon-content";
    std::string author;
    std::string description;
    std::string license;
    std::string homepage;
    int schemaVersion = 1;
    int apiVersion = 1;
    std::vector<core::AddonVisualSourceDesc> visualSources;
};

bool validAddonId(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (!alnum(id.front())) return false;
    for (char c : id) {
        if (!alnum(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return id.find("..") == std::string::npos;
}

bool validAddonNodeType(const std::string& type) {
    if (type.empty() || type.size() > 96) return false;
    for (char c : type) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-')
            return false;
    }
    return true;
}

std::string sanitizedNodePart(const std::string& value) {
    std::string out;
    for (char c : value) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        else
            out.push_back('_');
    }
    if (out.empty()) out = "source";
    return out;
}

std::vector<core::NodeParamSpec> defaultGridParams() {
    std::vector<core::NodeParamSpec> params;
    auto addFloat = [&](const char* key, const char* label, float lo, float hi, float value) {
        core::NodeParamSpec p;
        p.key = key;
        p.label = label;
        p.type = core::NodeParamSpec::Type::Float;
        p.minimum = lo;
        p.maximum = hi;
        p.default_value = value;
        params.push_back(std::move(p));
    };
    auto addColor = [&](const char* key, const char* label, const char* value) {
        core::NodeParamSpec p;
        p.key = key;
        p.label = label;
        p.type = core::NodeParamSpec::Type::Color;
        p.default_text = value;
        params.push_back(std::move(p));
    };
    addFloat("cells", "Cells", 2.0f, 64.0f, 8.0f);
    addFloat("line_width", "Line Width", 0.5f, 32.0f, 2.0f);
    addColor("background", "Background", "#080B0F");
    addColor("line_color", "Line Color", "#80FFD2");
    addColor("accent", "Accent", "#FF9F0A");
    addFloat("speed", "Scroll Speed", 0.0f, 4.0f, 0.25f);
    addFloat("offset", "Offset", 0.0f, 1.0f, 0.0f);
    return params;
}

bool parseManifestJson(const json& root, ParsedAddonManifest& out, QString* error) {
    auto fail = [&](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (!root.is_object()) return fail(QStringLiteral("Manifest add-on harus berupa objek JSON."));
    out = ParsedAddonManifest{};
    out.schemaVersion = root.value("schemaVersion", 1);
    if (out.schemaVersion != 1)
        return fail(QStringLiteral("schemaVersion manifest tidak didukung: %1")
                        .arg(out.schemaVersion));
    out.id = root.value("id", std::string());
    if (!validAddonId(out.id))
        return fail(QStringLiteral("Manifest id add-on tidak valid (huruf kecil/angka/._-, maks 64)."));
    out.name = root.value("name", out.id);
    if (out.name.empty()) out.name = out.id;
    out.version = root.value("version", std::string());
    if (out.version.empty() || out.version.size() > 48)
        return fail(QStringLiteral("Manifest add-on membutuhkan field version."));
    out.kind = root.value("kind", std::string("addon-content"));
    if (out.kind.empty()) out.kind = "addon-content";
    out.author = root.value("author", std::string());
    out.description = root.value("description", std::string());
    out.license = root.value("license", std::string());
    out.homepage = root.value("homepage", std::string());
    out.apiVersion = root.value("apiVersion", 1);
    if (out.apiVersion != 1)
        return fail(QStringLiteral("apiVersion add-on tidak didukung: %1").arg(out.apiVersion));

    const auto providesIt = root.find("provides");
    if (providesIt != root.end() && providesIt->is_object()) {
        const auto sourcesIt = providesIt->find("visualSources");
        if (sourcesIt != providesIt->end()) {
            if (!sourcesIt->is_array())
                return fail(QStringLiteral("provides.visualSources harus berupa array."));
            for (const json& item : *sourcesIt) {
                if (!item.is_object()) return fail(QStringLiteral("Entri visualSources tidak valid."));
                core::AddonVisualSourceDesc desc;
                desc.addonId = out.id;
                const std::string sourceId = item.value("id", std::string());
                desc.type = item.value("type", std::string());
                if (desc.type.empty()) {
                    if (sourceId.empty())
                        return fail(QStringLiteral("Visual source add-on membutuhkan id atau type."));
                    desc.type = "addon." + sanitizedNodePart(out.id) + "." +
                                sanitizedNodePart(sourceId);
                }
                if (!validAddonNodeType(desc.type) || desc.type.rfind("addon.", 0) != 0)
                    return fail(QStringLiteral("visualSource type harus diawali 'addon.' dan valid."));
                desc.label = item.value("label", item.value("name", sourceId.empty() ? out.name : sourceId));
                desc.renderer = item.value("renderer", std::string("grid"));
                if (desc.renderer != "grid")
                    return fail(QStringLiteral("Renderer visual source tidak didukung: %1")
                                    .arg(QString::fromStdString(desc.renderer)));
                desc.description = item.value("description", std::string());
                const auto paramsIt = item.find("params");
                if (paramsIt != item.end() && paramsIt->is_array()) {
                    for (const json& pj : *paramsIt) {
                        if (!pj.is_object()) continue;
                        core::NodeParamSpec p;
                        p.key = pj.value("key", std::string());
                        if (p.key.empty()) continue;
                        p.label = pj.value("label", p.key);
                        const std::string type = pj.value("type", std::string("float"));
                        if (type == "float") {
                            p.type = core::NodeParamSpec::Type::Float;
                            p.minimum = pj.value("min", 0.0f);
                            p.maximum = pj.value("max", 1.0f);
                            if (p.maximum < p.minimum) std::swap(p.minimum, p.maximum);
                            p.default_value = pj.value("default", p.minimum);
                        } else if (type == "color") {
                            p.type = core::NodeParamSpec::Type::Color;
                            p.default_text = pj.value("default", std::string("#80FFD2"));
                        } else if (type == "choice") {
                            p.type = core::NodeParamSpec::Type::Choice;
                            if (pj.contains("choices") && pj["choices"].is_array())
                                for (const json& c : pj["choices"])
                                    if (c.is_string()) p.choices.push_back(c.get<std::string>());
                            if (p.choices.empty()) continue;
                            p.default_text = pj.value("default", p.choices.front());
                        } else if (type == "bool") {
                            p.type = core::NodeParamSpec::Type::Bool;
                            p.default_bool = pj.value("default", false);
                        } else if (type == "text") {
                            p.type = core::NodeParamSpec::Type::Text;
                            p.default_text = pj.value("default", std::string());
                        } else {
                            return fail(QStringLiteral("Tipe parameter visual source tidak didukung: %1")
                                            .arg(QString::fromStdString(type)));
                        }
                        desc.params.push_back(std::move(p));
                    }
                }
                if (desc.params.empty() && desc.renderer == "grid")
                    desc.params = defaultGridParams();
                out.visualSources.push_back(std::move(desc));
            }
        }
    }
    return true;
}

bool readManifestFile(const QString& path, ParsedAddonManifest& out, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Manifest add-on tidak dapat dibaca.");
        return false;
    }
    json parsed;
    try {
        parsed = json::parse(file.readAll().toStdString());
    } catch (const std::exception&) {
        if (error) *error = QStringLiteral("Manifest rona-addon.json bukan JSON valid.");
        return false;
    }
    return parseManifestJson(parsed, out, error);
}

QString findManifestFile(const QString& directory) {
    if (directory.isEmpty() || !QDir(directory).exists()) return {};
    QString best;
    QDirIterator it(directory, {QStringLiteral("rona-addon.json")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (best.isEmpty() || path.size() < best.size()) best = path;
    }
    return best;
}

bool readZipManifest(const QString& zipPath, ParsedAddonManifest& out, QString* error) {
    mz_zip_archive zip{};
    const QByteArray native = QDir::toNativeSeparators(zipPath).toUtf8();
    if (!mz_zip_reader_init_file(&zip, native.constData(), 0)) {
        if (error) *error = QStringLiteral("Arsip ZIP add-on rusak atau tidak didukung.");
        return false;
    }
    int chosen = -1;
    size_t bestDepth = static_cast<size_t>(-1);
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) continue;
        QString relative;
        if (!safeArchiveEntryPath(QString::fromUtf8(stat.m_filename), &relative)) continue;
        if (QFileInfo(relative).fileName().compare(QStringLiteral("rona-addon.json"),
                                                   Qt::CaseInsensitive) != 0)
            continue;
        const size_t depth = static_cast<size_t>(relative.count(QLatin1Char('/')));
        if (chosen < 0 || depth < bestDepth) {
            chosen = static_cast<int>(i);
            bestDepth = depth;
        }
    }
    if (chosen < 0) {
        mz_zip_reader_end(&zip);
        if (error) *error = QStringLiteral("Arsip add-on tidak berisi rona-addon.json.");
        return false;
    }
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(chosen), &size, 0);
    if (!data || size == 0 || size > 4 * 1024 * 1024) {
        if (data) mz_free(data);
        mz_zip_reader_end(&zip);
        if (error) *error = QStringLiteral("Manifest rona-addon.json di arsip tidak valid.");
        return false;
    }
    bool ok = false;
    try {
        const json parsed = json::parse(std::string(static_cast<const char*>(data), size));
        ok = parseManifestJson(parsed, out, error);
    } catch (const std::exception&) {
        if (error) *error = QStringLiteral("Manifest rona-addon.json bukan JSON valid.");
    }
    mz_free(data);
    mz_zip_reader_end(&zip);
    return ok;
}

} // namespace

AddonManager::AddonManager(QObject* parent) : QObject(parent) {
    network_ = new QNetworkAccessManager(this);
    connect(this, &AddonManager::progress, this,
            [this](const QString& id, int, const QString& message) {
                progressMessages_[id.toStdString()] = message;
            });
    loadState();
    syncAddonVisualSources();
}

AddonManager::~AddonManager() {
    cancelled_ = true;
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    cleanupActive();
}

QString AddonManager::addonsRoot() const {
    return QDir(Paths::settingsDir()).filePath(QStringLiteral("addons"));
}

QString AddonManager::stateFilePath() const {
    return QDir(Paths::settingsDir()).filePath(QStringLiteral("addons.json"));
}

void AddonManager::loadCatalog() {
    catalogError_.clear();
    QString path = qEnvironmentVariable("RONA_ADDONS_CATALOG").trimmed();
    if (path.isEmpty())
        path = QDir(Paths::resourceDir()).filePath(QStringLiteral("addons/catalog.json"));
    std::string error;
    catalog_ = core::loadAddonCatalogFile(path.toStdString(), &error);
    catalogError_ = QString::fromStdString(error);
    loadState();
    syncAddonVisualSources();
    for (const core::AddonEntry& entry : catalog_.addons)
        emit changed(QString::fromStdString(entry.id));
}

void AddonManager::reloadState() {
    loadState();
    syncAddonVisualSources();
    for (const auto& [id, state] : states_)
        emit changed(QString::fromStdString(id));
    for (const core::AddonEntry& entry : catalog_.addons)
        emit changed(QString::fromStdString(entry.id));
}

void AddonManager::loadState() {
    states_.clear();
    QFile input(stateFilePath());
    if (!input.open(QIODevice::ReadOnly)) return;
    try {
        const json root = json::parse(input.readAll().toStdString());
        if (!root.is_object()) return;
        const auto addonsIt = root.find("addons");
        if (addonsIt == root.end() || !addonsIt->is_object()) return;
        for (const auto& [id, value] : addonsIt->items()) {
            if (!value.is_object()) continue;
            StateEntry state;
            state.version = value.value("version", std::string());
            state.directory = value.value("directory", std::string());
            state.executable = value.value("executable", std::string());
            state.installedAt = value.value("installedAt", std::string());
            state.source = value.value("source", std::string());
            state.hash = value.value("hash", std::string());
            state.name = value.value("name", std::string());
            state.description = value.value("description", std::string());
            state.author = value.value("author", std::string());
            state.license = value.value("license", std::string());
            state.homepage = value.value("homepage", std::string());
            state.kind = value.value("kind", std::string("addon-content"));
            state.local = value.value("local", false);
            state.enabled = value.value("enabled", true);
            // State files live in the user profile; never trust a tampered directory path.
            QString safeDir;
            const std::string prefix = id + "/";
            if (state.directory.rfind(prefix, 0) == 0 &&
                state.directory.find('\\') == std::string::npos &&
                state.directory.find("..") == std::string::npos &&
                safeArchiveEntryPath(QString::fromStdString(state.directory), &safeDir) &&
                safeDir == QString::fromStdString(state.directory))
                states_[id] = std::move(state);
        }
    } catch (const std::exception&) {
        states_.clear();
    }
}

bool AddonManager::saveState() const {
    try {
        json root = json::object();
        root["schemaVersion"] = 1;
        json addons = json::object();
        for (const auto& [id, state] : states_) {
            addons[id] = json{{"version", state.version},
                              {"directory", state.directory},
                              {"executable", state.executable},
                              {"installedAt", state.installedAt},
                              {"source", state.source},
                              {"hash", state.hash},
                              {"name", state.name},
                              {"description", state.description},
                              {"author", state.author},
                              {"license", state.license},
                              {"homepage", state.homepage},
                              {"kind", state.kind},
                              {"local", state.local},
                              {"enabled", state.enabled}};
        }
        root["addons"] = std::move(addons);
        const std::string text = root.dump(2);
        QDir().mkpath(Paths::settingsDir());
        QSaveFile output(stateFilePath());
        if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        output.write(text.data(), static_cast<qint64>(text.size()));
        return output.commit();
    } catch (const std::exception&) {
        return false;
    }
}

const core::AddonEntry* AddonManager::findEntry(const std::string& id) const {
    for (const core::AddonEntry& entry : catalog_.addons)
        if (entry.id == id) return &entry;
    return nullptr;
}

QString AddonManager::absoluteInstalledDir(const StateEntry& state) const {
    return QDir(addonsRoot()).filePath(QString::fromStdString(state.directory));
}

QString AddonManager::absoluteExecutablePath(const StateEntry& state) const {
    if (state.executable.empty()) return {};
    return QDir(absoluteInstalledDir(state)).filePath(QString::fromStdString(state.executable));
}

AddonManager::ViewState AddonManager::buildView(const core::AddonEntry& entry) const {
    ViewState view;
    view.id = QString::fromStdString(entry.id);
    view.name = QString::fromStdString(entry.name);
    view.version = QString::fromStdString(entry.version);
    view.author = QString::fromStdString(entry.author);
    view.description = QString::fromStdString(entry.description);
    view.homepage = QString::fromStdString(entry.homepage);
    view.license = QString::fromStdString(entry.license);
    view.kind = QString::fromStdString(entry.kind);
    view.platform = QString::fromStdString(core::currentAddonPlatform());
    const core::AddonAsset* asset =
        core::selectAddonAsset(entry, core::currentAddonPlatform());
    if (asset) {
        view.assetAvailable = true;
        view.assetFile = QString::fromStdString(asset->file);
        view.assetSize = asset->size;
        view.archiveKind = QString::fromStdString(core::addonArchiveKind(*asset));
    }
    if (auto it = states_.find(entry.id); it != states_.end()) {
        const StateEntry& state = it->second;
        const QString dir = absoluteInstalledDir(state);
        if (QFileInfo(dir).isDir()) {
            view.installed = true;
            view.installedVersion = QString::fromStdString(state.version);
            view.installedPath = dir;
            view.enabled = state.enabled;
            view.local = state.local;
            const QString executable = absoluteExecutablePath(state);
            if (!executable.isEmpty() && QFileInfo::exists(executable)) {
                view.executableFound = true;
                view.executablePath = executable;
            }
        }
    }
    view.busy = activeId_ == view.id;
    if (view.busy) {
        view.downloading = !activeTempPath_.isEmpty() && reply_ != nullptr;
        view.progress = received_ > 0 && asset && asset->size > 0
                            ? static_cast<int>(std::clamp(
                                  5.0 + 75.0 * static_cast<double>(received_) /
                                            static_cast<double>(asset->size),
                                  5.0, 80.0))
                            : 0;
    }
    if (auto err = errors_.find(entry.id); err != errors_.end()) view.error = err->second;
    if (auto msg = progressMessages_.find(entry.id); msg != progressMessages_.end())
        view.statusText = msg->second;
    if (!catalogError_.isEmpty() && catalog_.addons.empty())
        view.error = catalogError_;
    return view;
}

AddonManager::ViewState AddonManager::buildLocalView(const std::string& id,
                                                     const StateEntry& state) const {
    ViewState view;
    view.id = QString::fromStdString(id);
    view.name = QString::fromStdString(state.name.empty() ? id : state.name);
    view.version = QString::fromStdString(state.version);
    view.author = QString::fromStdString(state.author);
    view.description = QString::fromStdString(state.description);
    view.homepage = QString::fromStdString(state.homepage);
    view.license = QString::fromStdString(state.license);
    view.kind = QString::fromStdString(state.kind);
    view.platform = QString::fromStdString(core::currentAddonPlatform());
    view.local = true;
    view.enabled = state.enabled;
    const QString dir = absoluteInstalledDir(state);
    if (QFileInfo(dir).isDir()) {
        view.installed = true;
        view.installedVersion = QString::fromStdString(state.version);
        view.installedPath = dir;
        const QString executable = absoluteExecutablePath(state);
        if (!executable.isEmpty() && QFileInfo::exists(executable)) {
            view.executableFound = true;
            view.executablePath = executable;
        }
    }
    view.busy = activeId_ == view.id;
    if (auto err = errors_.find(id); err != errors_.end()) view.error = err->second;
    if (auto msg = progressMessages_.find(id); msg != progressMessages_.end())
        view.statusText = msg->second;
    return view;
}

std::vector<AddonManager::ViewState> AddonManager::entries() const {
    std::vector<ViewState> out;
    out.reserve(catalog_.addons.size() + states_.size());
    std::set<std::string> listed;
    for (const core::AddonEntry& entry : catalog_.addons) {
        out.push_back(buildView(entry));
        listed.insert(entry.id);
    }
    for (const auto& [id, state] : states_) {
        if (listed.count(id)) continue;
        out.push_back(buildLocalView(id, state));
    }
    return out;
}

AddonManager::ViewState AddonManager::entry(const QString& id) const {
    const std::string idStd = id.toStdString();
    if (const core::AddonEntry* found = findEntry(idStd)) return buildView(*found);
    if (auto it = states_.find(idStd); it != states_.end())
        return buildLocalView(idStd, it->second);
    ViewState empty;
    empty.id = id;
    return empty;
}

void AddonManager::syncAddonVisualSources() {
    std::vector<core::AddonVisualSourceDesc> all;
    std::set<std::string> seenTypes;
    for (const auto& [id, state] : states_) {
        if (!state.enabled) continue;
        const QString manifestPath = findManifestFile(absoluteInstalledDir(state));
        if (manifestPath.isEmpty()) continue;
        ParsedAddonManifest manifest;
        QString error;
        if (!readManifestFile(manifestPath, manifest, &error)) continue;
        for (core::AddonVisualSourceDesc& desc : manifest.visualSources) {
            if (!seenTypes.insert(desc.type).second) continue;
            if (desc.addonId.empty()) desc.addonId = id;
            all.push_back(std::move(desc));
        }
    }
    core::setAddonVisualSources(std::move(all));
}

bool AddonManager::installLocalZip(const QString& zipPath, QString* error) {
    auto fail = [&](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (!activeId_.isEmpty())
        return fail(QStringLiteral("Selesaikan install/cancel add-on yang sedang berjalan dulu."));
    const QFileInfo info(zipPath);
    if (!info.isFile()) return fail(QStringLiteral("File ZIP add-on tidak ditemukan."));
    if (!info.fileName().endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive))
        return fail(QStringLiteral("Install from ZIP membutuhkan file arsip .zip."));

    ParsedAddonManifest manifest;
    if (!readZipManifest(zipPath, manifest, error)) return false;

    core::AddonAsset asset;
    asset.file = info.fileName().toStdString();
    asset.size = info.size();
    QFile input(zipPath);
    if (!input.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("File ZIP add-on tidak dapat dibaca."));
    QCryptographicHash hasher(QCryptographicHash::Sha256);
    hasher.addData(&input);
    asset.sha256 = hasher.result().toHex().toStdString();
    input.close();

    QString extractError;
    if (!validateArchive(zipPath, asset, &extractError)) return fail(extractError);

    QDir().mkpath(addonsRoot());
    const QString staging = QDir(addonsRoot()).filePath(
        QStringLiteral(".staging-local-%1-%2")
            .arg(QString::fromStdString(manifest.id))
            .arg(QCoreApplication::applicationPid()));
    QDir(staging).removeRecursively();
    if (!extractArchive(zipPath, staging, asset, &extractError)) {
        QDir(staging).removeRecursively();
        return fail(extractError);
    }
    const QString extractedManifest = findManifestFile(staging);
    if (extractedManifest.isEmpty()) {
        QDir(staging).removeRecursively();
        return fail(QStringLiteral("rona-addon.json tidak ditemukan setelah ekstrak."));
    }
    ParsedAddonManifest verified;
    QString verifyError;
    if (!readManifestFile(extractedManifest, verified, &verifyError) ||
        verified.id != manifest.id || verified.version != manifest.version) {
        QDir(staging).removeRecursively();
        return fail(verifyError.isEmpty()
                        ? QStringLiteral("Manifest add-on berubah/tidak konsisten setelah ekstrak.")
                        : verifyError);
    }

    const QString id = QString::fromStdString(manifest.id);
    const QString finalDir =
        QDir(addonsRoot()).filePath(QStringLiteral("%1/%2").arg(id, QString::fromStdString(manifest.version)));
    QDir().mkpath(QFileInfo(finalDir).dir().absolutePath());
    if (QDir(finalDir).exists()) QDir(finalDir).removeRecursively();
    if (!QDir().rename(staging, finalDir)) {
        QDir(staging).removeRecursively();
        return fail(QStringLiteral("Gagal memindahkan add-on ke folder terpasang."));
    }
    const QString addonDir = QDir(addonsRoot()).filePath(id);
    const QString currentName = QFileInfo(finalDir).fileName();
    QDirIterator oldIt(addonDir, QDir::Dirs | QDir::NoDotAndDotDot);
    while (oldIt.hasNext()) {
        const QString old = oldIt.next();
        if (QFileInfo(old).fileName() != currentName) QDir(old).removeRecursively();
    }

    StateEntry state;
    state.version = manifest.version;
    state.directory = QStringLiteral("%1/%2").arg(id, QString::fromStdString(manifest.version)).toStdString();
    state.executable = findExecutable(finalDir).toStdString();
    state.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    state.source = "local:" + QDir::toNativeSeparators(info.absoluteFilePath()).toStdString();
    state.hash = asset.sha256;
    state.name = manifest.name;
    state.description = manifest.description;
    state.author = manifest.author;
    state.license = manifest.license;
    state.homepage = manifest.homepage;
    state.kind = manifest.kind;
    state.local = true;
    state.enabled = true;
    states_[manifest.id] = state;
    errors_.erase(manifest.id);
    progressMessages_[manifest.id] = QStringLiteral("Terpasang");
    saveState();
    syncAddonVisualSources();
    emit progress(id, 100, QStringLiteral("Terpasang"));
    emit changed(id);
    return true;
}

bool AddonManager::setEnabled(const QString& id, bool enabled) {
    const std::string idStd = id.toStdString();
    auto it = states_.find(idStd);
    if (it == states_.end()) return false;
    if (it->second.enabled == enabled) return true;
    it->second.enabled = enabled;
    saveState();
    syncAddonVisualSources();
    emit changed(id);
    return true;
}

bool AddonManager::isEnabled(const QString& id) const {
    const auto it = states_.find(id.toStdString());
    return it != states_.end() && it->second.enabled;
}

void AddonManager::beginDownload() {
    const core::AddonEntry* entry = findEntry(activeId_.toStdString());
    if (!entry) return;
    const core::AddonAsset* asset =
        core::selectAddonAsset(*entry, core::currentAddonPlatform());
    if (!asset) return;
    activeAsset_ = *asset;
    const QString downloadDir = QDir(Paths::cacheDir()).filePath(QStringLiteral("Addons"));
    QDir().mkpath(downloadDir);
    activeTempPath_ = QDir(downloadDir).filePath(
        QString::fromStdString(asset->file) + QStringLiteral(".part"));
    QFile::remove(activeTempPath_);
    received_ = 0;
    const QUrl url(QString::fromStdString(asset->url));
    // Local file URLs are used by offline catalogs and tests; HTTP(S) goes through QNAM.
    if (url.isLocalFile()) {
        localDownload_ = true;
        const QString source = url.toLocalFile();
        if (!QFileInfo(source).isFile() || !QFile::copy(source, activeTempPath_)) {
            setFailure(activeId_, QStringLiteral("File add-on lokal tidak dapat dibaca."));
            return;
        }
        received_ = QFileInfo(activeTempPath_).size();
        emit progress(activeId_, 80,
                      QStringLiteral("Mengunduh… %1 MB").arg(received_ / (1024.0 * 1024.0), 0,
                                                             'f', 1));
        emit changed(activeId_);
        const QString id = activeId_;
        QTimer::singleShot(0, this, [this, id] {
            if (cancelled_ || activeId_ != id) return;
            afterDownloadSucceeded();
        });
        return;
    }
    localDownload_ = false;
    file_ = new QFile(activeTempPath_, this);
    if (!file_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString failedId = activeId_;
        setFailure(failedId, QStringLiteral("Tidak dapat menulis file add-on sementara."));
        return;
    }
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Rona-AddonManager/1.0"));
    reply_ = network_->get(request);
    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        if (!reply_ || !file_) return;
        const QByteArray chunk = reply_->readAll();
        if (looksLikeHtmlError(chunk) && received_ == 0) {
            // GitHub sometimes returns an HTML error page for a missing asset.
            pendingError_ = QStringLiteral("Server mengembalikan halaman HTML, bukan arsip add-on.");
            cancelled_ = true;
            reply_->abort();
            return;
        }
        file_->write(chunk);
        received_ += chunk.size();
        const int percent =
            activeAsset_.size > 0
                ? static_cast<int>(std::clamp(
                      5.0 + 75.0 * static_cast<double>(received_) /
                                  static_cast<double>(activeAsset_.size),
                      5.0, 80.0))
                : 40;
        emit progress(activeId_, percent, QStringLiteral("Mengunduh… %1 MB")
                                               .arg(received_ / (1024.0 * 1024.0), 0, 'f', 1));
        emit changed(activeId_);
    });
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        (void)total;
        if (received > received_) {
            received_ = received;
            const int percent =
                activeAsset_.size > 0
                    ? static_cast<int>(std::clamp(
                          5.0 + 75.0 * static_cast<double>(received_) /
                                      static_cast<double>(activeAsset_.size),
                          5.0, 80.0))
                    : 40;
            emit progress(activeId_, percent, QStringLiteral("Mengunduh… %1 MB")
                                                   .arg(received_ / (1024.0 * 1024.0), 0, 'f',
                                                        1));
            emit changed(activeId_);
        }
    });
    connect(reply_, &QNetworkReply::finished, this, [this] { onDownloadFinished(); });
    emit progress(activeId_, 5, QStringLiteral("Mengunduh…"));
    emit changed(activeId_);
}

void AddonManager::install(const QString& id) {
    if (!activeId_.isEmpty()) return;
    const core::AddonEntry* entry = findEntry(id.toStdString());
    if (!entry) return;
    const core::AddonAsset* asset =
        core::selectAddonAsset(*entry, core::currentAddonPlatform());
    if (!asset) {
        emit changed(id);
        return;
    }
    activeId_ = id;
    activeAsset_ = *asset;
    errors_.erase(id.toStdString());
    progressMessages_.erase(id.toStdString());
    cancelled_ = false;
    pendingError_.clear();
    received_ = 0;
    activeTempPath_.clear();
    activeStagingDir_.clear();
    activeFinalDir_.clear();
    emit progress(id, 2, QStringLiteral("Menyiapkan unduhan…"));
    emit changed(id);
    beginDownload();
}

void AddonManager::onDownloadFinished() {
    QNetworkReply* reply = reply_;
    reply_.clear();
    const QString id = activeId_;
    if (!reply) return;
    if (file_) {
        const QByteArray tail = reply->readAll();
        if (!cancelled_ && !tail.isEmpty()) file_->write(tail);
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    const bool netError = reply->error() != QNetworkReply::NoError;
    const QString netErrorText = reply->errorString();
    reply->deleteLater();
    if (cancelled_ || id.isEmpty()) {
        if (!id.isEmpty()) {
            if (!pendingError_.isEmpty())
                setFailure(id, pendingError_);
            else {
                cleanupActive();
                activeId_.clear();
                emit progress(id, 0, QStringLiteral("Dibatalkan"));
                emit changed(id);
            }
        }
        return;
    }
    if (netError) {
        setFailure(id, QStringLiteral("Gagal mengunduh: %1").arg(netErrorText));
        return;
    }
    afterDownloadSucceeded();
}

void AddonManager::afterDownloadSucceeded() {
    const QString id = activeId_;
    if (id.isEmpty()) return;
    emit progress(id, 84, QStringLiteral("Memverifikasi paket…"));
    emit changed(id);
    QCoreApplication::processEvents();
    QString error;
    if (!verifyChecksum(activeTempPath_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    verifyAndInstall();
}

bool AddonManager::verifyChecksum(const QString& path, const core::AddonAsset& asset,
                                  QString* error) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("File unduhan tidak dapat dibaca.");
        return false;
    }
    const qint64 actualSize = file.size();
    if (asset.size > 0 && actualSize != asset.size) {
        if (error)
            *error = QStringLiteral("Ukuran paket tidak sesuai (diharapkan %1 byte, didapat %2).")
                         .arg(asset.size)
                         .arg(actualSize);
        return false;
    }
    if (!asset.sha256.empty()) {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file)) {
            if (error) *error = QStringLiteral("Gagal menghitung SHA-256 paket.");
            return false;
        }
        const QString actual = QString::fromLatin1(hash.result().toHex());
        if (actual.compare(QString::fromStdString(asset.sha256), Qt::CaseInsensitive) != 0) {
            if (error) *error = QStringLiteral("Checksum SHA-256 tidak cocok — instalasi dibatalkan.");
            return false;
        }
    }
    return true;
}

bool AddonManager::validateArchive(const QString& path, const core::AddonAsset& asset,
                                   QString* error) const {
    const std::string kind = core::addonArchiveKind(asset);
    if (kind != "zip") {
        // tar.gz from the pinned catalog: list entries with the system tar and apply the
        // same traversal/absolute-path guard before extracting.
        const QString tarProgram = QStandardPaths::findExecutable(QStringLiteral("tar"));
        if (tarProgram.isEmpty()) {
            if (error) *error = QStringLiteral("Ekstraktor tar tidak tersedia di sistem.");
            return false;
        }
        QProcess process;
        process.start(tarProgram, {QStringLiteral("-tzf"), path});
        if (!process.waitForStarted(10000) || !process.waitForFinished(30000) ||
            process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            if (error) *error = QStringLiteral("Arsip TAR.GZ add-on rusak atau tidak didukung.");
            return false;
        }
        const QByteArray listing = process.readAllStandardOutput();
        const QList<QByteArray> lines = listing.split('\n');
        int entries = 0;
        for (const QByteArray& rawLine : lines) {
            const QString line = QString::fromUtf8(rawLine).trimmed();
            if (line.isEmpty()) continue;
            ++entries;
            QString relative;
            if (!safeArchiveEntryPath(line, &relative)) {
                if (error) *error = QStringLiteral("Arsip add-on berisi path tidak aman.");
                return false;
            }
        }
        if (entries == 0 || entries > 50000) {
            if (error) *error = QStringLiteral("Jumlah entri arsip add-on tidak valid.");
            return false;
        }
        return true;
    }
    mz_zip_archive zip{};
    const QByteArray native = QDir::toNativeSeparators(path).toUtf8();
    if (!mz_zip_reader_init_file(&zip, native.constData(), 0)) {
        if (error) *error = QStringLiteral("Arsip ZIP add-on rusak atau tidak didukung.");
        return false;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    if (count == 0 || count > 50000) {
        mz_zip_reader_end(&zip);
        if (error) *error = QStringLiteral("Jumlah entri arsip add-on tidak valid.");
        return false;
    }
    mz_uint64 totalUncompressed = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Entri ZIP add-on tidak dapat dibaca.");
            return false;
        }
        QString relative;
        const QByteArray entryName(stat.m_filename);
        const bool isDirectoryEntry =
            stat.m_is_directory ||
            (entryName.endsWith('/') && entryName != "/");
        if (!safeArchiveEntryPath(QString::fromUtf8(entryName), &relative)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Arsip add-on berisi path tidak aman.");
            return false;
        }
        if (isDirectoryEntry) continue;
        totalUncompressed += stat.m_uncomp_size;
        if (totalUncompressed > (2ull << 30)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Isi arsip add-on terlalu besar.");
            return false;
        }
    }
    mz_zip_reader_end(&zip);
    return true;
}

bool AddonManager::extractArchive(const QString& archive, const QString& destination,
                                  const core::AddonAsset& asset, QString* error) const {
    QDir().mkpath(destination);
    const std::string kind = core::addonArchiveKind(asset);
    QString program;
    QStringList arguments;
#if defined(_WIN32)
    // bsdtar (shipped with Windows 10 1803+) extracts both ZIP and TAR.GZ, unlike
    // PowerShell Expand-Archive which rejects the ".part" temporary file extension.
    program = QStringLiteral("tar.exe");
    if (kind == "zip")
        arguments = {QStringLiteral("-xf"), archive, QStringLiteral("-C"), destination};
    else
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
#elif defined(__APPLE__)
    if (kind == "zip") {
        program = QStringLiteral("/usr/bin/ditto");
        arguments = {QStringLiteral("-x"), QStringLiteral("-k"), archive, destination};
    } else {
        program = QStringLiteral("/usr/bin/tar");
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
    }
#else
    if (kind == "zip") {
        program = QStringLiteral("unzip");
        arguments = {QStringLiteral("-q"), QStringLiteral("-o"), archive, QStringLiteral("-d"),
                     destination};
    } else {
        program = QStringLiteral("tar");
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
    }
#endif
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, arguments);
    if (!process.waitForStarted(10000)) {
        if (error) *error = QStringLiteral("Gagal menjalankan ekstraktor arsip add-on.");
        return false;
    }
    if (!process.waitForFinished(180000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        if (error)
            *error = QStringLiteral("Gagal mengekstrak arsip add-on: %1")
                         .arg(QString::fromLocal8Bit(process.readAll()).trimmed());
        return false;
    }
    // Keep downloaded archives from carrying the macOS quarantine flag into the add-on app.
#if defined(__APPLE__)
    QProcess xattr;
    xattr.start(QStringLiteral("/usr/bin/xattr"),
                {QStringLiteral("-dr"), QStringLiteral("com.apple.quarantine"), destination});
    xattr.waitForFinished(10000);
#endif
    return true;
}

QString AddonManager::findExecutable(const QString& directory) const {
    QDir root(directory);
    if (!root.exists()) return {};
#if defined(__APPLE__)
    QDirIterator it(directory, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (!path.endsWith(QStringLiteral(".app"), Qt::CaseInsensitive)) continue;
        const QString macosDir = QDir(path).filePath(QStringLiteral("Contents/MacOS"));
        const QStringList binaries = QDir(macosDir).entryList(QDir::Files | QDir::Executable);
        if (!binaries.isEmpty()) return root.relativeFilePath(path);
        // Some archives lose the executable bit on extraction; the bundle is still launchable
        // through LaunchServices (QDesktopServices::openUrl).
        if (!QDir(macosDir).entryList(QDir::Files).isEmpty()) return root.relativeFilePath(path);
    }
    return {};
#elif defined(_WIN32)
    QStringList candidates;
    QDirIterator it(directory, {QStringLiteral("*.exe")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) candidates << it.next();
    std::sort(candidates.begin(), candidates.end(), [](const QString& a, const QString& b) {
        const bool ap = a.contains(QStringLiteral("p0rt4l"), Qt::CaseInsensitive);
        const bool bp = b.contains(QStringLiteral("p0rt4l"), Qt::CaseInsensitive);
        if (ap != bp) return ap;
        return a.size() < b.size();
    });
    if (candidates.isEmpty()) return {};
    return root.relativeFilePath(candidates.front());
#else
    QStringList candidates;
    QDirIterator it(directory, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        if (info.isExecutable() && !info.suffix().isEmpty()) candidates << info.filePath();
    }
    if (candidates.isEmpty()) return {};
    return root.relativeFilePath(candidates.front());
#endif
}

void AddonManager::verifyAndInstall() {
    const QString id = activeId_;
    const std::string idStd = id.toStdString();
    const core::AddonEntry* entry = findEntry(idStd);
    if (!entry) {
        setFailure(id, QStringLiteral("Add-on tidak ditemukan di katalog."));
        return;
    }
    QString error;
    if (!validateArchive(activeTempPath_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    QDir().mkpath(addonsRoot());
    activeStagingDir_ = QDir(addonsRoot()).filePath(
        QStringLiteral(".staging-%1-%2").arg(id).arg(QCoreApplication::applicationPid()));
    QDir(activeStagingDir_).removeRecursively();
    emit progress(id, 88, QStringLiteral("Mengekstrak paket…"));
    emit changed(id);
    QCoreApplication::processEvents();
    if (!extractArchive(activeTempPath_, activeStagingDir_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    const QString executable = findExecutable(activeStagingDir_);
    // P0RT4L (and future runnable add-ons) must contain an executable/app; content-only
    // add-ons are accepted when the archive is non-empty.
    if (executable.isEmpty() && QDir(activeStagingDir_).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
        setFailure(id, QStringLiteral("Arsip add-on kosong setelah diekstrak."));
        return;
    }
    activeFinalDir_ = QDir(addonsRoot()).filePath(
        QStringLiteral("%1/%2").arg(id, QString::fromStdString(entry->version)));
    QDir parent = QFileInfo(activeFinalDir_).dir();
    QDir().mkpath(parent.absolutePath());
    if (QDir(activeFinalDir_).exists()) QDir(activeFinalDir_).removeRecursively();
    if (!QDir().rename(activeStagingDir_, activeFinalDir_)) {
        setFailure(id, QStringLiteral("Gagal memindahkan add-on ke folder terpasang."));
        return;
    }
    activeStagingDir_.clear();
    // Drop older versions of the same add-on after a successful update.
    const QString addonDir = QDir(addonsRoot()).filePath(id);
    const QString currentName = QFileInfo(activeFinalDir_).fileName();
    QDirIterator oldIt(addonDir, QDir::Dirs | QDir::NoDotAndDotDot);
    while (oldIt.hasNext()) {
        const QString old = oldIt.next();
        if (QFileInfo(old).fileName() != currentName) QDir(old).removeRecursively();
    }
    StateEntry state;
    state.version = entry->version;
    state.directory = QStringLiteral("%1/%2").arg(id, QString::fromStdString(entry->version)).toStdString();
    state.executable = executable.toStdString();
    state.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    state.source = entry->homepage;
    state.hash = activeAsset_.sha256;
    state.enabled = true;
    state.name = entry->name;
    state.description = entry->description;
    state.author = entry->author;
    state.license = entry->license;
    state.homepage = entry->homepage;
    state.kind = entry->kind;
    state.local = false;
    states_[idStd] = state;
    saveState();
    syncAddonVisualSources();
    cleanupActive();
    activeId_.clear();
    emit progress(id, 100, QStringLiteral("Terpasang"));
    emit changed(id);
}

void AddonManager::setFailure(const QString& id, const QString& message) {
    cleanupActive();
    activeId_.clear();
    errors_[id.toStdString()] = message;
    emit progress(id, 0, message);
    emit changed(id);
}

void AddonManager::cleanupActive() {
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    if (!activeTempPath_.isEmpty()) QFile::remove(activeTempPath_);
    if (!activeStagingDir_.isEmpty() && QDir(activeStagingDir_).exists())
        QDir(activeStagingDir_).removeRecursively();
    activeStagingDir_.clear();
    activeTempPath_.clear();
}

void AddonManager::cancel(const QString& id) {
    if (activeId_ != id) return;
    cancelled_ = true;
    pendingError_.clear();
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
    }
    cleanupActive();
    activeId_.clear();
    emit progress(id, 0, QStringLiteral("Dibatalkan"));
    emit changed(id);
}

void AddonManager::uninstall(const QString& id) {
    if (activeId_ == id) {
        cancel(id);
        return;
    }
    const std::string idStd = id.toStdString();
    auto it = states_.find(idStd);
    if (it != states_.end()) {
        const QString dir = absoluteInstalledDir(it->second);
        if (QDir(dir).exists()) QDir(dir).removeRecursively();
        states_.erase(it);
    }
    const QString addonDir = QDir(addonsRoot()).filePath(id);
    if (QDir(addonDir).exists()) QDir(addonDir).removeRecursively();
    errors_.erase(idStd);
    progressMessages_.erase(idStd);
    saveState();
    syncAddonVisualSources();
    emit changed(id);
}

void AddonManager::openAddon(const QString& id) {
    auto it = states_.find(id.toStdString());
    if (it == states_.end()) return;
    const QString path = absoluteExecutablePath(it->second);
    if (path.isEmpty() || !QFileInfo::exists(path)) return;
    const QFileInfo info(path);
    if (info.isDir() || path.endsWith(QStringLiteral(".app"), Qt::CaseInsensitive)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        return;
    }
    QProcess::startDetached(path, {}, info.absolutePath());
}

} // namespace rona::platform
