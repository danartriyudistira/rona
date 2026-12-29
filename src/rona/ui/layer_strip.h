#pragma once

#include <QPixmap>
#include <QPoint>
#include <QWidget>

#include "rona/domain/model.h"

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QLineEdit;

namespace rona::ui {

inline constexpr char kLayerMimeType[] = "application/x-rona-layer";

class MiniFader;
class IconButton;

/// One Resolume-style layer strip: clear / bypass / solo, blend, M/A/V faders, crossfader
/// bus, layer monitor, transport, transition and the bottom name bar. The strip paints
/// itself and keeps the small controls as child widgets.
class LayerStrip : public QWidget {
    Q_OBJECT

public:
    explicit LayerStrip(int layer, QWidget* parent = nullptr);

    static constexpr int kCompactWidth = 70;
    static constexpr int kLeftWidth = 145;
    static constexpr int kFaderSectionWidth = 64;
    static constexpr int kRightWidth = 213;
    static constexpr int kControlsOnlyWidth = kLeftWidth + kRightWidth;
    static int preferredWidth(bool showSliders, bool showLeftControls, bool showRightControls);

    int layer() const { return layer_; }
    void setModel(const core::Layer& layer, bool selected, bool active, bool anySolo);
    /// Independent display groups: M/A/V sliders, left controls (X/B/S, blend,
    /// name/lock/bus) and right controls (monitor, SYNC/settings/autopilot/transport,
    /// transition T/Alpha).
    void setDisplayOptions(bool showSliders, bool showLeftControls, bool showRightControls);
    bool showSliders() const { return showSliders_; }
    bool showLeftControls() const { return showLeft_; }
    bool showRightControls() const { return showRight_; }
    /// Compatibility wrapper: compact = sliders only (controls hidden).
    void setCompactMode(bool compact) { setDisplayOptions(true, !compact, !compact); }
    bool compactMode() const { return !showLeft_ && !showRight_ && showSliders_; }
    void setMonitorPixmap(const QPixmap& pixmap);
    /// Transport ownership badge (Timeline/Override) and lock toggle shown on the strip.
    void setTransportBadge(bool locked, const QString& badge, const QColor& badgeColor);

signals:
    void selectRequested();
    void clearClicked();
    void bypassChanged(bool on);
    void soloChanged(bool on);
    void blendChanged(int index);
    void masterChanged(int value);
    void audioChanged(int value);
    void opacityChanged(int value);
    void crossfadeChanged(int side);
    void transitionSecsChanged(float secs);
    void transitionBlendChanged(int index);
    void renameRequested(const QString& name);
    void colorChanged(int color);
    void layerMenuRequested(const QPoint& globalPos);
    void syncToggled(bool on);
    void lockToggled(bool locked);
    void gearClicked();
    void autopilotClicked();
    void transportPrevious();
    void transportPlayPause();
    void transportNext();
    /// Internal layer drag: fromLayer was dropped on this strip (toLayer).
    void layerDropped(int fromLayer, int toLayer);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Region {
        None,
        Clear,
        Bypass,
        Solo,
        Blend,
        Monitor,
        Sync,
        Lock,
        Gear,
        Autopilot,
        Transport,
        Transition,
        TransitionBlend,
        Name,
        BusA,
        BusB,
        Fader,
        Color
    };

    Region regionAt(const QPoint& point) const;
    QString tooltipFor(Region region) const;
    QRect adjustedRect(const QRect& base) const;
    int rightBlockX() const;
    void openBlendMenu();
    void openTransitionTimeMenu();
    void openTransitionMenu();
    void openColorMenu(const QPoint& globalPos);
    void startRename();
    void finishRename();

    int layer_ = 0;
    core::Layer model_;
    bool selected_ = false;
    bool active_ = false;
    bool anySolo_ = false;
    bool locked_ = false;
    bool showSliders_ = true;
    bool showLeft_ = true;
    bool showRight_ = true;
    QString ownerBadge_;
    QColor ownerBadgeColor_;
    bool hover_ = false;
    Region pressed_ = Region::None;
    Region hovered_ = Region::None;
    bool renaming_ = false;
    bool dragReady_ = false;
    bool suppressClick_ = false;
    bool dropActive_ = false;
    QPoint pressPos_;
    QPixmap monitor_;
    QPixmap scaledMonitor_;

    MiniFader* masterFader_ = nullptr;
    MiniFader* audioFader_ = nullptr;
    MiniFader* videoFader_ = nullptr;
    IconButton* gear_ = nullptr;
    IconButton* autopilot_ = nullptr;
    IconButton* prev_ = nullptr;
    IconButton* playPause_ = nullptr;
    IconButton* next_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
};

} // namespace rona::ui
