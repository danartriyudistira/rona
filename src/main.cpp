#include <QApplication>
#include <QFile>
#include <QIcon>

#include <algorithm>
#include <cstdio>

#include "platform/obs_host.h"
#include "platform/paths.h"
#include "platform/mcp_server.h"
#include "platform/preferences.h"
#include "platform/spout_sender.h"
#include "render/audio_engine.h"
#include "render/composition_source.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));

    for (const QString& candidate : {
             QApplication::applicationDirPath() + QStringLiteral("/assets/icon.ico"),
             QApplication::applicationDirPath() + QStringLiteral("/assets/icon.png"),
             QStringLiteral("assets/icon.ico"),
             QStringLiteral("assets/icon.png")}) {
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
        rona::ui::MainWindow window;
        rona::platform::McpServer::instance().setMainWindow(&window);
        rona::render::setMixState(window.mixState());
        std::fprintf(stderr, "rona-audio engine running=%d\n",
                     rona::render::AudioEngine::instance().running() ? 1 : 0);
        window.show();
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
