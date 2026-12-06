#include "ui/phase0_window.h"

#include <QStatusBar>
#include <QVBoxLayout>
#include <QWidget>

#include "ui/preview_display.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona {

Phase0Window::Phase0Window(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("Rona"));

    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    display_ = new PreviewDisplay(central);
    layout->addWidget(display_);
    setCentralWidget(central);

#if defined(RONA_HAVE_OBS)
    obs_data_t* settings = obs_data_create();
    obs_data_set_int(settings, "width", 1920);
    obs_data_set_int(settings, "height", 1080);
    source_ = obs_source_create_private("rona_composition", "Composition", settings);
    obs_data_release(settings);

    if (!source_) {
        // The stub should always exist; fall back so the shell still shows something.
        source_ = obs_source_create_private("color_source", "Phase 0", nullptr);
    }
    display_->setSource(source_);
#endif

    statusBar()->showMessage(source_ ? QStringLiteral("libobs: rona_composition")
                                     : QStringLiteral("libobs: no source"));
}

Phase0Window::~Phase0Window() {
    // Order matters: the display must go before the source it draws, and both before
    // obs_shutdown(), which happens when ObsHost is stopped by main().
    delete display_;
    display_ = nullptr;

#if defined(RONA_HAVE_OBS)
    if (source_) {
        obs_source_release(static_cast<obs_source_t*>(source_));
        source_ = nullptr;
    }
#endif
}

} // namespace rona
