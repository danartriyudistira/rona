#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QIcon>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <memory>

#include "rona/platform/obs_host.h"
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
            obs ? 1 : 0, rona::ObsHost::hasSource("dshow_input"),
            rona::ObsHost::hasSource("wasapi_input_capture"),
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
        if (argc > 1) {
            const QString argument = QString::fromLocal8Bit(argv[1]);
            if (argument.endsWith(QStringLiteral(".rona"), Qt::CaseInsensitive))
                window.openProjectPath(argument);
            else
                window.addVideo(argument);
        }
        rc = app.exec();
        rona::platform::McpServer::instance().setMainWindow(nullptr);
        rona::render::setMixState(nullptr);
    } // The window and its display are destroyed here, before libobs shuts down.

    host.stop();
    rona::platform::McpServer::instance().stop();
    return rc;
}
