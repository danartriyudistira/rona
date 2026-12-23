#include "rona/ui/output_window.h"

#include <QAction>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

#include "rona/ui/preview_display.h"
#include "rona/ui/theme.h"

namespace rona {
namespace {

QAction* addFitAction(QMenu& menu, const QString& text, core::FitMode mode,
                      core::FitMode current, QObject* context,
                      const std::function<void(core::FitMode)>& apply) {
    QAction* action = menu.addAction(text);
    action->setCheckable(true);
    action->setChecked(current == mode);
    QObject::connect(action, &QAction::triggered, context, [apply, mode] { apply(mode); });
    return action;
}

} // namespace

OutputWindow::OutputWindow(void* source, int compW, int compH, QWidget* parent)
    : QWidget(parent, Qt::Window | Qt::WindowStaysOnTopHint) {
    setObjectName(QStringLiteral("outputWindow"));
    setWindowTitle(QStringLiteral("Rona Output"));
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAutoFillBackground(true);
    ui::applyStoredStyle(this, QStringLiteral("background:#000000;"));
    setCursor(Qt::BlankCursor);
    compW_ = compW > 0 ? compW : 16;
    compH_ = compH > 0 ? compH : 9;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    display_ = new PreviewDisplay(this);
    display_->setBackgroundColor(0xFF000000u);
    display_->setTransformEditing(false);
    display_->setCursor(Qt::BlankCursor);
    display_->setProgramCanvas(true);
#if defined(RONA_HAVE_OBS)
    display_->setSource(source);
    display_->setCompositionSize(compW_, compH_);
#else
    (void)source;
#endif
    layout->addWidget(display_);
}

QSize OutputWindow::windowedSizeFor(QScreen* screen) const {
    QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
    const int maxWidth = std::max(320, available.width() - 120);
    const int maxHeight = std::max(180, available.height() - 120);
    int width = std::min(960, maxWidth);
    int height = static_cast<int>(std::lround(static_cast<double>(width) * compH_ / compW_));
    if (height > maxHeight) {
        height = maxHeight;
        width = static_cast<int>(std::lround(static_cast<double>(height) * compW_ / compH_));
    }
    return QSize(std::max(160, width), std::max(90, height));
}

void OutputWindow::openOn(QScreen* screen, bool fullscreen, const QSize& windowSize) {
    screen_ = screen;
    requestedFullscreen_ = fullscreen;
    const QSize target =
        windowSize.isValid() && !windowSize.isEmpty() ? windowSize : windowedSizeFor(screen);

    if (screen) {
        const QRect available = screen->availableGeometry();
        const QRect geometry(QPoint(available.center().x() - target.width() / 2,
                                    available.center().y() - target.height() / 2),
                             target);
        windowGeometry_ = geometry;
        setGeometry(geometry);
        setScreen(screen);
    } else {
        resize(target);
    }

    if (requestedFullscreen_) {
        showFullScreen();
        if (screen) setGeometry(screen->geometry());
    } else {
        showNormal();
    }
    raise();
    activateWindow();
}

void OutputWindow::setFullscreen(bool on) {
    if (requestedFullscreen_ == on) return;
    requestedFullscreen_ = on;
    if (on) {
        if (!isFullScreen()) windowGeometry_ = geometry();
        showFullScreen();
        if (screen_) setGeometry(screen_->geometry());
    } else {
        showNormal();
        applyWindowGeometry();
    }
    raise();
}

void OutputWindow::applyWindowGeometry() {
    if (windowGeometry_.isValid()) setGeometry(windowGeometry_);
}

void OutputWindow::setFitMode(core::FitMode mode) {
    if (display_) display_->setFitMode(mode);
}

core::FitMode OutputWindow::fitMode() const {
    return display_ ? display_->fitMode() : core::FitMode::Fit;
}

void OutputWindow::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Escape:
        close();
        event->accept();
        return;
    case Qt::Key_F:
    case Qt::Key_F11:
        setFullscreen(!requestedFullscreen_);
        event->accept();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void OutputWindow::mouseDoubleClickEvent(QMouseEvent* event) {
    setFullscreen(!requestedFullscreen_);
    event->accept();
}

void OutputWindow::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    QAction* windowed = menu.addAction(QStringLiteral("Windowed"));
    windowed->setCheckable(true);
    windowed->setChecked(!requestedFullscreen_);
    connect(windowed, &QAction::triggered, this, [this] { setFullscreen(false); });
    QAction* full = menu.addAction(QStringLiteral("Fullscreen  (F11)"));
    full->setCheckable(true);
    full->setChecked(requestedFullscreen_);
    connect(full, &QAction::triggered, this, [this] { setFullscreen(true); });

    menu.addSeparator();
    auto* fitMenu = menu.addMenu(QStringLiteral("Fit"));
    const core::FitMode current = fitMode();
    auto apply = [this](core::FitMode mode) { setFitMode(mode); };
    addFitAction(*fitMenu, QStringLiteral("Fit (letterbox)"), core::FitMode::Fit, current, this,
                 apply);
    addFitAction(*fitMenu, QStringLiteral("Fill (crop)"), core::FitMode::Fill, current, this,
                 apply);
    addFitAction(*fitMenu, QStringLiteral("1:1 pixels"), core::FitMode::OneToOne, current, this,
                 apply);
    addFitAction(*fitMenu, QStringLiteral("Stretch"), core::FitMode::Stretch, current, this,
                 apply);

    menu.addSeparator();
    connect(menu.addAction(QStringLiteral("Close  (Esc)")), &QAction::triggered, this,
            [this] { close(); });
    menu.exec(event->globalPos());
}

void OutputWindow::closeEvent(QCloseEvent* event) {
    emit closed();
    QWidget::closeEvent(event);
}

} // namespace rona
