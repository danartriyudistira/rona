#include "ui/interact_window.h"

#include <QVBoxLayout>

#include "ui/preview_display.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::ui {

InteractWindow::InteractWindow(QWidget* parent, void* source, const QString& title)
    : QDialog(parent), source_(source) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(1280, 720);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    view_ = new PreviewDisplay(this);
    view_->setSource(source);
    view_->setInteractionSource(source);
    // A second window showing the same source must not change the composition viewport.
    view_->setDrivesOutputSize(false);
    layout->addWidget(view_);
    view_->setFocus();
}

InteractWindow::~InteractWindow() {
    if (view_) {
        view_->setInteractionSource(nullptr);
        view_->setSource(nullptr);
        view_ = nullptr;
    }
#if defined(RONA_HAVE_OBS)
    if (source_) {
        obs_source_release(static_cast<obs_source_t*>(source_));
        source_ = nullptr;
    }
#endif
}

} // namespace rona::ui
