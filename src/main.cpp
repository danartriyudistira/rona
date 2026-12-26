#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QIcon>
#include <QTimer>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>

#include <QDir>

#include "rona/platform/obs_host.h"
#include "rona/domain/platform_sources.h"
#include "rona/platform/paths.h"
#include "rona/platform/mcp_server.h"
#include "rona/platform/preferences.h"
#include "rona/platform/spout_sender.h"
#include "rona/platform/update_checker.h"
#include "rona/engine/audio_engine.h"
#include "rona/engine/composition_source.h"
#include "rona/ui/main_window.h"
#include "rona/ui/splash_screen.h"
#include "rona/ui/theme.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

/// Minimal crash log: one append-only file under the active cache dir. Crash handlers
/// avoid Qt/allocations and only use stdio/time so they still work after heap corruption.
std::string g_crashLogPath;

void writeCrashLine(const char* kind, unsigned long code, void* address) {
    if (g_crashLogPath.empty()) return;
    std::FILE* file = std::fopen(g_crashLogPath.c_str(), "ab");
    if (!file) return;
    const std::time_t now = std::time(nullptr);
    char stamp[64] = "unknown-time";
    if (const std::tm* tm = std::localtime(&now))
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm);
    std::fprintf(file, "%s %s code=0x%08lX address=%p\n", stamp, kind, code, address);
    std::fflush(file);
    std::fclose(file);
}

void appendCrashLogMessage(const char* message) {
    if (g_crashLogPath.empty()) return;
    std::FILE* file = std::fopen(g_crashLogPath.c_str(), "ab");
    if (!file) return;
    const std::time_t now = std::time(nullptr);
    char stamp[64] = "unknown-time";
    if (const std::tm* tm = std::localtime(&now))
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm);
    std::fprintf(file, "%s %s\n", stamp, message);
    std::fflush(file);
    std::fclose(file);
}

void crashSignalHandler(int sig) {
    writeCrashLine("signal", static_cast<unsigned long>(sig), nullptr);
    std::_Exit(128 + sig);
}

#if defined(_WIN32)
LONG WINAPI crashExceptionFilter(EXCEPTION_POINTERS* info) {
    unsigned long code = 0;
    void* address = nullptr;
    if (info && info->ExceptionRecord) {
        code = static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode);
        address = info->ExceptionRecord->ExceptionAddress;
    }
    writeCrashLine("unhandled-exception", code, address);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

struct CrashLogSession {
    ~CrashLogSession() { appendCrashLogMessage("session end"); }
};

void initCrashLog() {
    const QString logDir = rona::Paths::cacheDir() + QStringLiteral("/logs");
    QDir().mkpath(logDir);
    g_crashLogPath = (logDir + QStringLiteral("/crash.log")).toStdString();
    std::signal(SIGSEGV, crashSignalHandler);
    std::signal(SIGILL, crashSignalHandler);
    std::signal(SIGFPE, crashSignalHandler);
    std::signal(SIGABRT, crashSignalHandler);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(crashExceptionFilter);
#endif
    const std::string header = std::string("session start version=") + RONA_VERSION +
                               " commit=" + RONA_GIT_COMMIT;
    appendCrashLogMessage(header.c_str());
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));
    QApplication::setApplicationVersion(rona::UpdateChecker::currentVersion());

    for (const QString& candidate : {
             rona::Paths::resourceDir() + QStringLiteral("/branding/icon.ico"),
             rona::Paths::resourceDir() + QStringLiteral("/branding/icon.png"),
             QStringLiteral("resources/branding/icon.ico"),
             QStringLiteral("resources/branding/icon.png")}) {
        if (QFile::exists(candidate)) {
            app.setWindowIcon(QIcon(candidate));
            break;
        }
    }

    rona::Paths::ensure();
    initCrashLog();
    CrashLogSession crashLogSession;
    if (qEnvironmentVariableIsSet("RONA_TEST_CRASH")) std::abort(); // crash-log test hook
    rona::Preferences::instance().load();
    rona::ui::applyTheme(app, QString::fromStdString(rona::Preferences::instance().theme));
    rona::platform::SpoutSender::instance().configure(
        rona::Preferences::instance().video.spoutEnabled,
        rona::Preferences::instance().video.spoutSenderName);

    const bool smokeRun = qEnvironmentVariableIsSet("RONA_SMOKE") ||
                          qEnvironmentVariableIsSet("RONA_SMOKE_CYCLES");
    const QString capturePath = qEnvironmentVariable("RONA_SPLASH_CAPTURE");
    const bool showSplash = !smokeRun && !qEnvironmentVariableIsSet("RONA_NO_SPLASH");

    std::unique_ptr<rona::ui::SplashScreen> splash;
    std::unique_ptr<rona::UpdateChecker> updateChecker;
    if (showSplash) {
        splash = std::make_unique<rona::ui::SplashScreen>();
        splash->show();
        splash->raise();
        app.processEvents(QEventLoop::ExcludeUserInputEvents);

        updateChecker = std::make_unique<rona::UpdateChecker>();
        QObject::connect(
            updateChecker.get(), &rona::UpdateChecker::infoChanged, splash.get(),
            [screen = splash.get()](const rona::UpdateInfo& info) {
                screen->setUpdateInfo(info);
                std::fprintf(stderr, "rona: update check state=%d latest=%s message=%s\n",
                             static_cast<int>(info.state), info.latestVersion.toUtf8().constData(),
                             info.message.toUtf8().constData());
            });
        updateChecker->check();

        // Deterministic splash capture for visual checks: renders the real splash with the
        // live update state, saves it as PNG, then exits without building the main window.
        if (!capturePath.isEmpty()) {
            int delay = 2600;
            if (qEnvironmentVariableIsSet("RONA_SPLASH_CAPTURE_DELAY_MS"))
                delay = std::max(200, qEnvironmentVariableIntValue("RONA_SPLASH_CAPTURE_DELAY_MS"));
            QTimer::singleShot(delay, &app, [screen = splash.get(), capturePath] {
                screen->grab().save(capturePath);
                QCoreApplication::quit();
            });
            const int rc = app.exec();
            updateChecker->abort();
            return rc;
        }
    }

    if (splash) {
        splash->setStartupStatus(QStringLiteral("Memulai mesin audio & video\u2026"));
        app.processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    rona::ObsHost host;
    const bool obs = host.start();
    if (obs) rona::render::registerSources();
    rona::platform::McpServer::instance().start();

    // Headless check for CI and for verifying the libobs bootstrap without a window.
    if (qEnvironmentVariableIsSet("RONA_SMOKE")) {
        std::printf(
            "rona: obs=%d camera=%d audio_in=%d image=%d media=%d composition=%d\n",
            obs ? 1 : 0, rona::ObsHost::hasSource(rona::platform_sources::kCamera),
            rona::ObsHost::hasSource(rona::platform_sources::kAudioInput),
            rona::ObsHost::hasSource("image_source"),
            rona::ObsHost::hasSource("ffmpeg_source"),
            rona::ObsHost::hasSource("rona_composition"));
        host.stop();
        rona::platform::McpServer::instance().stop();
        return obs ? 0 : 1;
    }

    // Lifecycle stress: repeated startup/shutdown with a source created and destroyed,
    // to prove libobs can be hosted by a standalone app without leaking or crashing.
    if (qEnvironmentVariableIsSet("RONA_SMOKE_CYCLES")) {
        host.stop();
        const int cycles = std::max(1, qEnvironmentVariableIntValue("RONA_SMOKE_CYCLES"));
        for (int i = 0; i < cycles; ++i) {
            rona::ObsHost cycleHost;
            if (!cycleHost.start()) {
                std::fprintf(stderr, "rona: cycle %d start failed\n", i + 1);
                return 1;
            }
            rona::render::registerSources();
#if defined(RONA_HAVE_OBS)
            obs_source_t* source =
                obs_source_create_private("rona_composition", "Cycle", nullptr);
            if (!source) {
                std::fprintf(stderr, "rona: cycle %d source create failed\n", i + 1);
                return 1;
            }
            obs_source_release(source);
#endif
            cycleHost.stop();
            if ((i + 1) % 10 == 0) std::fprintf(stderr, "rona: cycles %d\n", i + 1);
        }
        std::printf("rona: cycles=%d ok\n", cycles);
        return 0;
    }

    int rc = 0;
    {
        if (splash) {
            splash->setStartupStatus(QStringLiteral("Menyiapkan antarmuka\u2026"));
            app.processEvents(QEventLoop::ExcludeUserInputEvents);
        }
        rona::ui::MainWindow window;
        rona::platform::McpServer::instance().setMainWindow(&window);
        rona::render::setMixState(window.mixState());
        std::fprintf(stderr, "rona-audio engine running=%d\n",
                     rona::render::AudioEngine::instance().running() ? 1 : 0);
        window.show();
        if (updateChecker) updateChecker->extendDeadline(4800);
        if (splash) {
            splash->finishWhenReady();
            splash->raise();
        }
        bool openedArgument = false;
        if (argc > 1) {
            const QString argument = QString::fromLocal8Bit(argv[1]);
            if (argument.endsWith(QStringLiteral(".rona"), Qt::CaseInsensitive)) {
                openedArgument = true;
                window.openProjectPath(argument);
            } else {
                window.addVideo(argument);
            }
        }
        // Fresh installs start on the bundled showcase project once. A project passed on
        // the command line, a recovered autosave or a second launch bypasses it.
        auto& preferences = rona::Preferences::instance();
        if (!openedArgument && !preferences.defaultProjectOpened &&
            !qEnvironmentVariableIsSet("RONA_NO_DEFAULT_PROJECT")) {
            const QString bundledProject = rona::Paths::defaultProjectPath();
            if (!bundledProject.isEmpty()) {
                // Work on a writable copy under Documents/Rona so File > Save never writes
                // into the signed app bundle. An existing user copy is opened as-is.
                const QString userCopy = rona::Paths::contentDir() +
                                         QStringLiteral("/Rona Demo V020.rona");
                QString openPath = userCopy;
                if (!QFile::exists(userCopy)) {
                    QDir().mkpath(rona::Paths::contentDir());
                    if (!QFile::copy(bundledProject, userCopy)) openPath = bundledProject;
                }
                if (window.openProjectPath(openPath)) {
                    preferences.defaultProjectOpened = true;
                    preferences.save();
                    std::fprintf(stderr, "rona: default project opened %s\n",
                                 openPath.toUtf8().constData());
                }
            }
        }
        rc = app.exec();
        rona::platform::McpServer::instance().setMainWindow(nullptr);
        rona::render::setMixState(nullptr);
    } // The window and its display are destroyed here, before libobs shuts down.

    host.stop();
    rona::platform::McpServer::instance().stop();
    return rc;
}
