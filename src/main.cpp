#include <QApplication>

#include <cstdio>

#include "platform/obs_host.h"
#include "platform/paths.h"
#include "render/composition_source.h"
#include "ui/phase0_window.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));

    rona::Paths::ensure();

    rona::ObsHost host;
    const bool obs = host.start();
    if (obs) rona::render::registerSources();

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
        return obs ? 0 : 1;
    }

    int rc = 0;
    {
        rona::Phase0Window window;
        window.resize(1280, 720);
        window.show();
        rc = app.exec();
    } // The window and its display are destroyed here, before libobs shuts down.

    host.stop();
    return rc;
}
