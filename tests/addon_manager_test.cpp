#include <catch_amalgamated.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QVector>

#include <functional>
#include <string>

#include <miniz.h>

#include "rona/domain/addon_catalog.h"
#include "rona/platform/addon_manager.h"
#include "nodes/core/node_registry.h"

namespace {

QCoreApplication& qtApp() {
    // Reuse an application another test translation unit already created. The app must be
    // a QGuiApplication (offscreen) because some core-model tests paint text with QPainter.
    if (QCoreApplication::instance())
        return *QCoreApplication::instance();
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char arg0[] = "rona-tests";
    static char* argv[] = {arg0, nullptr};
    static QGuiApplication app(argc, argv);
    return app;
}

struct EnvGuard {
    QByteArray name;
    QByteArray old;
    bool had = false;

    EnvGuard(const char* key, const QByteArray& value)
        : name(key), old(qgetenv(key)), had(qEnvironmentVariableIsSet(key)) {
        qputenv(name.constData(), value);
    }
    ~EnvGuard() {
        if (had)
            qputenv(name.constData(), old);
        else
            qunsetenv(name.constData());
    }
};

bool writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return file.write(data) == data.size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

QByteArray sha256Of(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return hash.result().toHex();
}

bool writeZip(const QString& path, const QVector<QPair<QByteArray, QByteArray>>& entries) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    mz_zip_archive archive{};
    const QByteArray native = QDir::toNativeSeparators(path).toUtf8();
    if (!mz_zip_writer_init_file(&archive, native.constData(), 0)) return false;
    bool ok = true;
    for (const auto& [name, data] : entries) {
        if (!mz_zip_writer_add_mem(&archive, name.constData(), data.constData(),
                                   static_cast<size_t>(data.size()), MZ_BEST_COMPRESSION)) {
            ok = false;
            break;
        }
    }
    if (!mz_zip_writer_finalize_archive(&archive)) ok = false;
    if (!mz_zip_writer_end(&archive)) ok = false;
    return ok;
}

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return true;
}

std::string catalogPlatformKey() {
#if defined(_WIN32)
    return "windows-x64";
#elif defined(__linux__)
    return "linux-x64";
#else
    return "macos";
#endif
}

QString makeCatalog(const QString& dir, const QString& id, const QString& archivePath,
                    const QString& file, const QString& sha256, qint64 size,
                    const QString& version = QStringLiteral("1.2.3")) {
    QJsonObject asset;
    asset[QStringLiteral("file")] = file;
    asset[QStringLiteral("url")] = QUrl::fromLocalFile(archivePath).toString();
    asset[QStringLiteral("size")] = static_cast<double>(size);
    asset[QStringLiteral("sha256")] = sha256;
    QJsonObject assets;
    assets[QString::fromStdString(catalogPlatformKey())] = asset;
    QJsonObject entry;
    entry[QStringLiteral("id")] = id;
    entry[QStringLiteral("name")] = QStringLiteral("Test Addon");
    entry[QStringLiteral("version")] = version;
    entry[QStringLiteral("author")] = QStringLiteral("Rona Tests");
    entry[QStringLiteral("kind")] = QStringLiteral("addon-archive");
    entry[QStringLiteral("description")] = QStringLiteral("Test add-on archive");
    entry[QStringLiteral("homepage")] = QStringLiteral("https://example.invalid/test-addon");
    entry[QStringLiteral("license")] = QStringLiteral("MIT");
    entry[QStringLiteral("assets")] = assets;
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = 1;
    root[QStringLiteral("updatedAt")] = QStringLiteral("2026-12-30");
    root[QStringLiteral("addons")] = QJsonArray{entry};
    const QString path = QDir(dir).filePath(QStringLiteral("catalog.json"));
    writeFile(path, QJsonDocument(root).toJson(QJsonDocument::Indented));
    return path;
}

} // namespace

TEST_CASE("Add-on catalog parses entries and selects platform assets") {
    const std::string json = R"JSON({
        "schemaVersion": 1,
        "updatedAt": "2026-12-30",
        "addons": [
            {
                "id": "p0rt4l",
                "name": "P0RT4L",
                "version": "3.0",
                "author": "swtdr34mz",
                "kind": "addon-archive",
                "description": "Plugin hub",
                "homepage": "https://github.com/swtdr34mz-afk/P0RT4L",
                "license": "MPL-2.0",
                "assets": {
                    "windows-x64": {"file": "P0RT4L-3.0-Windows.zip", "url": "https://example.invalid/win.zip", "size": 10, "sha256": "AA"},
                    "macos": {"file": "P0RT4L-3.0-macOS.zip", "url": "https://example.invalid/mac.zip", "size": 20, "sha256": "bb"},
                    "linux-x64": {"file": "P0RT4L-3.0-Linux.tar.gz", "url": "https://example.invalid/linux.tar.gz", "size": 30, "sha256": "cc"}
                }
            },
            {
                "id": "bad-url",
                "name": "Bad URL",
                "version": "1.0",
                "assets": {"linux-x64": {"file": "x.zip", "url": "ftp://example.invalid/x.zip", "size": 1, "sha256": "dd"}}
            }
        ]
    })JSON";
    std::string error = "sentinel";
    const auto catalog = rona::core::parseAddonCatalogJson(json, &error);
    CHECK(error.empty());
    CHECK(catalog.schemaVersion == 1);
    REQUIRE(catalog.addons.size() == 1);
    const auto& entry = catalog.addons.front();
    CHECK(entry.id == "p0rt4l");
    CHECK(entry.version == "3.0");
    CHECK(entry.license == "MPL-2.0");
    CHECK(entry.assets.size() == 3);

    const auto* mac = rona::core::selectAddonAsset(entry, "macos");
    REQUIRE(mac != nullptr);
    CHECK(mac->file == "P0RT4L-3.0-macOS.zip");
    CHECK(mac->sha256 == "bb");
    const auto* macArm = rona::core::selectAddonAsset(entry, "macos-arm64");
    REQUIRE(macArm != nullptr);
    CHECK(macArm->file == "P0RT4L-3.0-macOS.zip");
    const auto* winArm = rona::core::selectAddonAsset(entry, "windows-arm64");
    REQUIRE(winArm != nullptr);
    CHECK(winArm->file == "P0RT4L-3.0-Windows.zip");
    const auto* linux = rona::core::selectAddonAsset(entry, "linux-x64");
    REQUIRE(linux != nullptr);
    CHECK(linux->file == "P0RT4L-3.0-Linux.tar.gz");
    CHECK(rona::core::selectAddonAsset(entry, "freebsd") == nullptr);
    CHECK(rona::core::addonArchiveKind(*linux) == "tar.gz");
    CHECK(rona::core::addonArchiveKind(*mac) == "zip");

    std::string badError;
    const auto bad = rona::core::parseAddonCatalogJson("{not json", &badError);
    CHECK(bad.addons.empty());
    CHECK_FALSE(badError.empty());

    std::string missingError;
    const auto missing = rona::core::parseAddonCatalogJson("[]", &missingError);
    CHECK(missing.addons.empty());
    CHECK_FALSE(missingError.empty());
}

TEST_CASE("Bundled add-on catalog pins platform assets for P0RT4L") {
    const std::string path =
        std::string(RONA_TEST_SOURCE_DIR) + "/resources/addons/catalog.json";
    std::string error;
    const auto catalog = rona::core::loadAddonCatalogFile(path, &error);
    CHECK(error.empty());
    REQUIRE_FALSE(catalog.addons.empty());
    const auto* p0rt4l = static_cast<const rona::core::AddonEntry*>(nullptr);
    for (const auto& entry : catalog.addons)
        if (entry.id == "p0rt4l") p0rt4l = &entry;
    REQUIRE(p0rt4l != nullptr);
    CHECK(p0rt4l->version == "3.1");
    CHECK(p0rt4l->license == "MPL-2.0");
    CHECK(p0rt4l->assets.size() == 3);
    CHECK(p0rt4l->assets.at("windows-x64").file == "P0RT4L-3.1-Windows.zip");
    CHECK(p0rt4l->assets.at("macos").file == "P0RT4L-3.1-macOS.zip");
    CHECK(p0rt4l->assets.at("linux-x64").file == "P0RT4L-3.1-Linux.tar.gz");
    CHECK(p0rt4l->assets.at("windows-x64").size == 3560192);
    CHECK(p0rt4l->assets.at("macos").size == 5442448);
    CHECK(p0rt4l->assets.at("linux-x64").size == 3242317);
    for (const auto& [platform, asset] : p0rt4l->assets) {
        CHECK(asset.size > 1000000);
        CHECK(asset.sha256.size() == 64);
        CHECK(asset.url.rfind("https://github.com/swtdr34mz-afk/P0RT4L/releases/", 0) == 0);
    }
    const auto* current = rona::core::selectAddonAsset(*p0rt4l, rona::core::currentAddonPlatform());
    REQUIRE(current != nullptr);
    CHECK(current->size > 1000000);

    const rona::core::AddonEntry* sourceGrid = nullptr;
    for (const auto& entry : catalog.addons)
        if (entry.id == "source-grid") sourceGrid = &entry;
    REQUIRE(sourceGrid != nullptr);
    CHECK(sourceGrid->version == "0.1.0");
    CHECK(sourceGrid->kind == "addon-content");
    CHECK(sourceGrid->assets.size() == 3);
    for (const auto& [platform, asset] : sourceGrid->assets) {
        CHECK(asset.file == "source-grid-0.1.0.zip");
        CHECK(asset.url.rfind("https://raw.githubusercontent.com/danartriyudistira/rona/main/"
                              "addons/source-grid-0.1.0.zip",
                              0) == 0);
        CHECK(asset.size > 100);
        CHECK(asset.sha256.size() == 64);
    }
    const auto* gridAsset =
        rona::core::selectAddonAsset(*sourceGrid, rona::core::currentAddonPlatform());
    REQUIRE(gridAsset != nullptr);
    CHECK(gridAsset->file == "source-grid-0.1.0.zip");
}

TEST_CASE("Source Grid add-on installs through the catalog and registers its node") {
    qtApp();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = tmp.path();
    EnvGuard appData("APPDATA", (root + "/appdata").toUtf8());
    EnvGuard cacheDir("RONA_CACHE_DIR", (root + "/cache").toUtf8());

    const QString repoZip = QString::fromUtf8(RONA_TEST_SOURCE_DIR) +
                            "/addons/source-grid-0.1.0.zip";
    REQUIRE(QFileInfo::exists(repoZip));
    const qint64 size = QFileInfo(repoZip).size();
    const QString sha = QString::fromLatin1(sha256Of(repoZip));
    const QString catalog = makeCatalog(root, QStringLiteral("source-grid"), repoZip,
                                        QStringLiteral("source-grid-0.1.0.zip"), sha, size,
                                        QStringLiteral("0.1.0"));
    EnvGuard catalogGuard("RONA_ADDONS_CATALOG", catalog.toUtf8());

    rona::platform::AddonManager manager;
    manager.loadCatalog();
    const auto initial = manager.entry(QStringLiteral("source-grid"));
    CHECK(initial.assetAvailable);
    CHECK(initial.assetFile == QStringLiteral("source-grid-0.1.0.zip"));
    CHECK(initial.assetSize == size);
    CHECK_FALSE(initial.installed);
    CHECK(rona::core::findNodeType("addon.source_grid") == nullptr);

    manager.install(QStringLiteral("source-grid"));
    REQUIRE(waitUntil([&] { return !manager.entry(QStringLiteral("source-grid")).busy; }));
    const auto installed = manager.entry(QStringLiteral("source-grid"));
    CHECK(installed.error.isEmpty());
    REQUIRE(installed.installed);
    CHECK(installed.enabled);
    CHECK_FALSE(installed.local);
    CHECK(installed.installedVersion == QStringLiteral("0.1.0"));
    const auto* spec = rona::core::findNodeType("addon.source_grid");
    REQUIRE(spec != nullptr);
    CHECK(spec->label == "Source Grid");
    CHECK(spec->renderer == "grid");
    CHECK(spec->category == rona::core::NodeCategory::VisualSource);

    manager.uninstall(QStringLiteral("source-grid"));
    CHECK(rona::core::findNodeType("addon.source_grid") == nullptr);
}

TEST_CASE("Add-on manager installs and uninstalls a local archive") {
    qtApp();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = tmp.path();
    EnvGuard appData("APPDATA", (root + "/appdata").toUtf8());
    EnvGuard cacheDir("RONA_CACHE_DIR", (root + "/cache").toUtf8());

    const QString archiveDir = root + "/archives";
    const QString archive = archiveDir + "/test-addon.zip";
    REQUIRE(writeZip(archive,
                     {{"P0RT4L.app/Contents/MacOS/P0RT4L", "#!/bin/sh\necho p0rt4l\n"},
                      {"P0RT4L.app/Contents/Info.plist", "<plist/>"},
                      {"README.txt", "hello addon"}}));
    const qint64 size = QFileInfo(archive).size();
    const QString sha = QString::fromLatin1(sha256Of(archive));
    REQUIRE(sha.size() == 64);
    const QString catalog = makeCatalog(root, QStringLiteral("testaddon"), archive,
                                        QStringLiteral("test-addon.zip"), sha, size);
    EnvGuard catalogGuard("RONA_ADDONS_CATALOG", catalog.toUtf8());

    rona::platform::AddonManager manager;
    manager.loadCatalog();
    const auto initial = manager.entries();
    REQUIRE(initial.size() == 1);
    CHECK(initial.front().id == QStringLiteral("testaddon"));
    CHECK(initial.front().assetAvailable);
    CHECK_FALSE(initial.front().installed);
    CHECK(initial.front().platform == QString::fromStdString(rona::core::currentAddonPlatform()));

    QStringList messages;
    QObject::connect(&manager, &rona::platform::AddonManager::progress,
                     &manager, [&](const QString&, int, const QString& message) {
                         messages << message;
                     });

    manager.install(QStringLiteral("testaddon"));
    REQUIRE(waitUntil([&] { return !manager.entry(QStringLiteral("testaddon")).busy; }));
    const auto installed = manager.entry(QStringLiteral("testaddon"));
    CHECK(installed.error.isEmpty());
    CHECK(installed.installed);
    CHECK(installed.installedVersion == QStringLiteral("1.2.3"));
    CHECK(installed.statusText == QStringLiteral("Terpasang"));
    CHECK(installed.installedPath.startsWith(QDir(root + "/appdata/Rona/addons").absolutePath()));
    CHECK(QDir(installed.installedPath).exists(QStringLiteral("README.txt")));
    CHECK(QFileInfo::exists(QDir(root + "/appdata/Rona/addons.json").absolutePath()));
    CHECK_FALSE(QFileInfo::exists(QDir(root + "/cache/Addons/test-addon.zip.part").absolutePath()));
#if defined(__APPLE__)
    CHECK(installed.executableFound);
    CHECK(installed.executablePath.endsWith(QStringLiteral("P0RT4L.app")));
#endif
    CHECK(messages.contains(QStringLiteral("Terpasang")));

    manager.uninstall(QStringLiteral("testaddon"));
    const auto removed = manager.entry(QStringLiteral("testaddon"));
    CHECK_FALSE(removed.installed);
    CHECK_FALSE(QDir(root + "/appdata/Rona/addons/testaddon").exists());
    const QString stateText = QString::fromUtf8(readFile(root + "/appdata/Rona/addons.json"));
    CHECK(stateText.contains(QStringLiteral("\"addons\"")));
    CHECK_FALSE(stateText.contains(QStringLiteral("testaddon")));
}

TEST_CASE("Add-on manager rejects checksum mismatch and zip-slip archives") {
    qtApp();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = tmp.path();
    EnvGuard appData("APPDATA", (root + "/appdata").toUtf8());
    EnvGuard cacheDir("RONA_CACHE_DIR", (root + "/cache").toUtf8());

    const QString archive = root + "/archives/bad.zip";
    REQUIRE(writeZip(archive, {{"README.txt", "payload"}}));
    const qint64 size = QFileInfo(archive).size();
    const QString realSha = QString::fromLatin1(sha256Of(archive));
    const QString wrongSha = QString(64, QLatin1Char('0'));
    REQUIRE(wrongSha != realSha);

    const QString badHashCatalog = makeCatalog(
        root + "/catalog-hash", QStringLiteral("badhash"), archive,
        QStringLiteral("bad.zip"), wrongSha, size);
    qputenv("RONA_ADDONS_CATALOG", badHashCatalog.toUtf8());
    rona::platform::AddonManager hashManager;
    hashManager.loadCatalog();
    hashManager.install(QStringLiteral("badhash"));
    REQUIRE(waitUntil([&] { return !hashManager.entry(QStringLiteral("badhash")).busy; }));
    const auto hashView = hashManager.entry(QStringLiteral("badhash"));
    CHECK_FALSE(hashView.installed);
    CHECK(hashView.error.contains(QStringLiteral("SHA-256")));
    CHECK_FALSE(QDir(root + "/appdata/Rona/addons/badhash").exists());

    // Build a valid archive, then rename a safe entry ("xx/evil.txt") in-place to
    // "../evil.txt" (same byte length) so the writer accepts it but extraction must reject it.
    const QString slipArchive = root + "/archives/slip.zip";
    REQUIRE(writeZip(slipArchive, {{"xx/evil.txt", "escaped"}, {"safe.txt", "ok"}}));
    QByteArray slipBytes = readFile(slipArchive);
    REQUIRE(slipBytes.contains("xx/evil.txt"));
    slipBytes.replace("xx/evil.txt", "../evil.txt");
    REQUIRE(writeFile(slipArchive, slipBytes));
    const qint64 slipSize = QFileInfo(slipArchive).size();
    const QString slipSha = QString::fromLatin1(sha256Of(slipArchive));
    const QString slipCatalog = makeCatalog(
        root + "/catalog-slip", QStringLiteral("slipaddon"), slipArchive,
        QStringLiteral("slip.zip"), slipSha, slipSize);
    qputenv("RONA_ADDONS_CATALOG", slipCatalog.toUtf8());
    rona::platform::AddonManager slipManager;
    slipManager.loadCatalog();
    slipManager.install(QStringLiteral("slipaddon"));
    REQUIRE(waitUntil([&] { return !slipManager.entry(QStringLiteral("slipaddon")).busy; }));
    const auto slipView = slipManager.entry(QStringLiteral("slipaddon"));
    CHECK_FALSE(slipView.installed);
    CHECK(slipView.error.contains(QStringLiteral("path tidak aman")));
    CHECK_FALSE(QFileInfo::exists(root + "/appdata/Rona/addons/evil.txt"));
    CHECK_FALSE(QFileInfo::exists(root + "/appdata/Rona/addons/slipaddon/1.2.3/safe.txt"));
    CHECK_FALSE(QFileInfo::exists(root + "/evil.txt"));
}

TEST_CASE("Add-on manager cancels a pending local install without leaving partial files") {
    qtApp();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = tmp.path();
    EnvGuard appData("APPDATA", (root + "/appdata").toUtf8());
    EnvGuard cacheDir("RONA_CACHE_DIR", (root + "/cache").toUtf8());

    const QString archive = root + "/archives/cancel.zip";
    REQUIRE(writeZip(archive, {{"README.txt", "payload"}}));
    const qint64 size = QFileInfo(archive).size();
    const QString sha = QString::fromLatin1(sha256Of(archive));
    const QString catalog = makeCatalog(root, QStringLiteral("canceladdon"), archive,
                                        QStringLiteral("cancel.zip"), sha, size);
    qputenv("RONA_ADDONS_CATALOG", catalog.toUtf8());
    rona::platform::AddonManager manager;
    manager.loadCatalog();

    manager.install(QStringLiteral("canceladdon"));
    CHECK(manager.entry(QStringLiteral("canceladdon")).busy);
    manager.cancel(QStringLiteral("canceladdon"));
    CHECK_FALSE(manager.entry(QStringLiteral("canceladdon")).busy);
    CHECK(manager.entry(QStringLiteral("canceladdon")).statusText == QStringLiteral("Dibatalkan"));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 80);

    const auto view = manager.entry(QStringLiteral("canceladdon"));
    CHECK_FALSE(view.installed);
    CHECK(view.error.isEmpty());
    CHECK_FALSE(QFileInfo::exists(root + "/cache/Addons/cancel.zip.part"));
    CHECK_FALSE(QDir(root + "/appdata/Rona/addons/canceladdon").exists());
}

TEST_CASE("Local ZIP add-on registers and unregisters a declarative visual source node") {
    qtApp();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = tmp.path();
    EnvGuard appData("APPDATA", (root + "/appdata").toUtf8());
    EnvGuard cacheDir("RONA_CACHE_DIR", (root + "/cache").toUtf8());

    const QString manifest = QStringLiteral(R"JSON({
      "schemaVersion": 1,
      "id": "test-source-grid",
      "name": "Test Source Grid",
      "version": "0.1.0",
      "kind": "addon-content",
      "apiVersion": 1,
      "author": "Rona Tests",
      "description": "Grid visual source test add-on",
      "license": "MIT",
      "provides": {
        "visualSources": [{
          "id": "grid",
          "type": "addon.test_source_grid",
          "label": "Test Grid",
          "renderer": "grid",
          "params": [
            {"key": "cells", "label": "Cells", "type": "float", "min": 2, "max": 64, "default": 8},
            {"key": "line_color", "label": "Line", "type": "color", "default": "#80FFD2"}
          ]
        }]
      }
    })JSON");
    const QString archive = root + "/archives/test-source-grid.zip";
    REQUIRE(writeZip(archive, {{"test-source-grid/rona-addon.json", manifest.toUtf8()},
                               {"test-source-grid/README.txt", "grid addon"}}));

    rona::platform::AddonManager manager;
    manager.loadCatalog();
    QString error;
    REQUIRE(manager.installLocalZip(archive, &error));
    CHECK(error.isEmpty());
    const auto installed = manager.entry(QStringLiteral("test-source-grid"));
    REQUIRE(installed.installed);
    REQUIRE(installed.enabled);
    CHECK(installed.local);
    CHECK(installed.version == QStringLiteral("0.1.0"));
    CHECK(installed.installedPath.startsWith(QDir(root + "/appdata/Rona/addons").absolutePath()));

    const auto* spec = rona::core::findNodeType("addon.test_source_grid");
    REQUIRE(spec != nullptr);
    CHECK(spec->label == "Test Grid");
    CHECK(spec->renderer == "grid");
    CHECK(spec->category == rona::core::NodeCategory::VisualSource);
    const auto defaults = rona::core::defaultParams(*spec);
    CHECK(defaults.value("cells", 0.0f) == Catch::Approx(8.0f));

    REQUIRE(manager.setEnabled(QStringLiteral("test-source-grid"), false));
    CHECK_FALSE(manager.entry(QStringLiteral("test-source-grid")).enabled);
    CHECK(rona::core::findNodeType("addon.test_source_grid") == nullptr);
    REQUIRE(manager.setEnabled(QStringLiteral("test-source-grid"), true));
    CHECK(rona::core::findNodeType("addon.test_source_grid") != nullptr);

    manager.uninstall(QStringLiteral("test-source-grid"));
    CHECK(rona::core::findNodeType("addon.test_source_grid") == nullptr);
    CHECK_FALSE(QDir(root + "/appdata/Rona/addons/test-source-grid").exists());

    const QString bad = root + "/archives/no-manifest.zip";
    REQUIRE(writeZip(bad, {{"README.txt", "no manifest"}}));
    error.clear();
    CHECK_FALSE(manager.installLocalZip(bad, &error));
    CHECK(error.contains(QStringLiteral("rona-addon.json")));
}
