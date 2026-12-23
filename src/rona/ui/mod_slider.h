#pragma once

#include <QWidget>

#include <array>
#include <functional>

#include "rona/domain/modulation.h"

class QComboBox;
class QEnterEvent;
class QLabel;
class QLineEdit;
class QToolButton;
class QVBoxLayout;
class QDoubleSpinBox;
class QSpinBox;
class QMenu;

namespace rona::ui {

class ParamSliderBar;

/// A parameter slider with a Resolume-style compact row, hover-revealed left gear popup
/// ("slider type"), and collapsible modulation drawer. The bar edits `baseValue`; the gear
/// popup selects the modulation mode ("slider type"); the drawer configures the active mode.
/// The actual effective value is pushed in by the host each tick.
class ModSlider : public QWidget {
    Q_OBJECT

public:
    explicit ModSlider(QWidget* parent = nullptr);

    void setLabel(const QString& text);
    void setDisplay(float multiplier, const QString& suffix);
    void setRange(float minimum, float maximum);
    /// Value added by the +/- buttons. Defaults to 1 for wide ranges and 0.01 for unit ones.
    void setStep(float step);
    void setDefaultValue(float value);
    /// Turns the bar into a momentary trigger button: pressing sends the maximum, releasing
    /// sends 0. Used for parameters that read as "held" (the virtual mouse clicks). The
    /// modulation drawer stays available, so Basic/BPM/Timeline can still drive it.
    void setTrigger(bool enabled);
    /// Disables the modulation drawer and range/needle display for parameters the engine
    /// cannot modulate (e.g. media playback speed).
    void setModulatable(bool enabled);

    void setConfig(const core::ModConfig& config);
    core::ModConfig config() const { return config_; }
    float minimum() const { return minimum_; }
    float maximum() const { return maximum_; }

    void setOnChange(std::function<void(const core::ModConfig&)> callback);
    void setEffective(float value);
    void setBandLevels(const std::array<float, 3>& levels);
    void openTypePopup();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void setBase(float value, bool emitChange);
    void setRangeHandles(float low, float high);
    void setMode(core::ModMode mode);
    void setDrawerOpen(bool open, bool notify = false);
    void rebuildBody();
    void showModeMenu(QWidget* anchor = nullptr);
    void updateModeButton();
    void emitChange();
    void updateValueText();
    void updateBadge();
    void installWheelGuards();

    QString formatValue(float value) const;

    ParamSliderBar* bar_ = nullptr;
    QToolButton* gearButton_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QToolButton* minusButton_ = nullptr;
    QToolButton* plusButton_ = nullptr;
    QLineEdit* valueEdit_ = nullptr;
    QToolButton* resetButton_ = nullptr;

    QWidget* drawer_ = nullptr;
    QToolButton* modeButton_ = nullptr;
    QToolButton* polarityButton_ = nullptr;
    QVBoxLayout* body_ = nullptr;
    QWidget* bandMeter_ = nullptr;
    std::array<float, 3> bandLevels_{0.0f, 0.0f, 0.0f};

    core::ModConfig config_{};
    QString paramName_;
    float minimum_ = 0.0f;
    float maximum_ = 1.0f;
    float displayScale_ = 1.0f;
    float step_ = 0.01f;
    float defaultValue_ = 0.0f;
    float effective_ = 0.0f;
    QString suffix_;
    bool editing_ = false;
    bool updating_ = false;
    bool modulatable_ = true;
    bool trigger_ = false;
    bool rowHovered_ = false;
    bool menuOpen_ = false;
    std::function<void(const core::ModConfig&)> onChange_;
};

} // namespace rona::ui
