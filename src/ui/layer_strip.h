#pragma once

#include <QPixmap>
#include <QWidget>

#include "core/model.h"

class QLineEdit;

namespace rona::ui {

class MiniFader;
class IconButton;

/// One Resolume-style layer strip: clear / bypass / solo, blend, M/A/V faders, crossfader
/// bus, layer monitor, transport, transition and the bottom name bar. The strip paints
/// itself and keeps the small controls as child widgets.
class LayerStrip : public QWidget {
    Q_OBJECT

public:
    explicit LayerStrip(int layer, QWidget* parent = nullptr);

    int layer() const { return layer_; }
    void setModel(const core::Layer& layer, bool selected, bool active, bool anySolo);
    void setMonitorPixmap(const QPixmap& pixmap);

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
    void gearClicked();
    void autopilotClicked();
    void transportPrevious();
    void transportPlayPause();
    void transportNext();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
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
    void openBlendMenu();
    void openTransitionMenu();
    void openColorMenu(const QPoint& globalPos);
    void startRename();
    void finishRename();

    int layer_ = 0;
    core::Layer model_;
    bool selected_ = false;
    bool active_ = false;
    bool anySolo_ = false;
    bool hover_ = false;
    Region pressed_ = Region::None;
    Region hovered_ = Region::None;
    bool renaming_ = false;
    QPixmap monitor_;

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
