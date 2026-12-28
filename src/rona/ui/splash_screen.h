#pragma once

#include <QElapsedTimer>
#include <QPixmap>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <functional>

#include "rona/platform/update_checker.h"

namespace rona::ui {

/// Frameless branded splash screen shown while RONA boots.
///
/// It paints the splash artwork full-bleed, overlays the "RONA - Live VJ Mixer by Syntetika"
/// wordmark on the empty left side, and renders a software-update card whose content
/// comes live from the GitHub repository (see platform::UpdateChecker).
///
/// All layout is authored in a 1376x768 design space and uniformly scaled to the window,
/// so the artwork keeps its exact aspect ratio on smaller displays.
class SplashScreen : public QWidget {
    Q_OBJECT
public:
    static constexpr int kDesignWidth = 1376;
    static constexpr int kDesignHeight = 768;

    /// `screen` chooses the screen to size/center on (defaults to the primary screen).
    explicit SplashScreen(QWidget* parent = nullptr, QScreen* screen = nullptr);
    ~SplashScreen() override;

    /// Updates the startup progress line at the bottom-left (e.g. "Memuat antarmuka...").
    void setStartupStatus(const QString& text);
    /// Feeds the GitHub update check result into the card.
    void setUpdateInfo(const rona::UpdateInfo& info);
    /// Called when the user clicks the primary "Update Sekarang" button on the card.
    void setOnUpdateRequested(std::function<void()> callback) {
        onUpdateRequested_ = std::move(callback);
    }
    /// Called once the main window is shown: starts the min-display + fade-out countdown.
    void finishWhenReady();
    /// Dismisses immediately (with the fade-out animation).
    void dismiss();
    /// About mode (View -> About): the splash stays open until clicked / Esc, shows a
    /// static footer marker instead of the startup spinner, and advertises how to close it.
    void setAboutMode(bool about);
    bool aboutMode() const { return aboutMode_; }

signals:
    void dismissed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void tick();
    void beginFade();
    void updateHitRects();
    void loadAssets();
    QPointF toDesign(const QPointF& pos) const;
    qint64 elapsedMs() const;

    QPixmap background_;
    QPixmap backgroundScaled_;
    QPixmap logo_;
    QTimer animTimer_;
    QElapsedTimer clock_;

    qint64 shownAtMs_ = 0;
    qint64 readyAtMs_ = -1;
    qint64 fadeStartMs_ = -1;
    int minDisplayMs_ = 2400;
    int postReadyWaitMs_ = 5200;
    bool ready_ = false;
    bool dismissing_ = false;
    bool aboutMode_ = false;

    rona::UpdateInfo update_;
    QString statusText_;
    QRectF repoRect_;
    QRectF updateRect_;
    bool hoverRepo_ = false;
    bool hoverUpdate_ = false;
    bool cursorHand_ = false;
    std::function<void()> onUpdateRequested_;
};

} // namespace rona::ui
