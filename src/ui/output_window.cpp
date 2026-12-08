#include "ui/output_window.h"

#include <QCloseEvent>
#include <QKeyEvent>
#include <QScreen>
#include <QVBoxLayout>

#include "ui/preview_display.h"

namespace rona {

OutputWindow::OutputWindow(void* source, int compW, int compH, QWidget* parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint) {
    setObjectName(QStringLiteral("outputWindow"));
    setWindowTitle(QStringLiteral("Rona Output"));
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAutoFillBackground(true);
    setStyleSheet(QStringLiteral("background:#000000;"));
    setCursor(Qt::BlankCursor);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    display_ = new PreviewDisplay(this);
    display_->setBackgroundColor(0xFF000000u);
    display_->setTransformEditing(false);
    display_->setCursor(Qt::BlankCursor);
#if defined(RONA_HAVE_OBS)
    display_->setSource(source);
    display_->setCompositionSize(compW, compH);
#else
    (void)source;
    (void)compW;
    (void)compH;
#endif
    layout->addWidget(display_);
}

void OutputWindow::openOn(QScreen* screen) {
    screen_ = screen;
    if (screen) {
        setGeometry(screen->geometry());
        setScreen(screen);
    }
    showFullScreen();
    if (screen) setGeometry(screen->geometry());
    raise();
    activateWindow();
}

void OutputWindow::setFitMode(core::FitMode mode) {
    if (display_) display_->setFitMode(mode);
}

core::FitMode OutputWindow::fitMode() const {
    return display_ ? display_->fitMode() : core::FitMode::Fit;
}

void OutputWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void OutputWindow::closeEvent(QCloseEvent* event) {
    emit closed();
    QWidget::closeEvent(event);
}

} // namespace rona
