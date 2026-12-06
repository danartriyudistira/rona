#pragma once

#include <QWidget>

#include <functional>

#include "core/modulation.h"

class QComboBox;
class QLabel;
class QSlider;
class QVBoxLayout;
class QDoubleSpinBox;
class QSpinBox;

namespace rona::ui {

/// A parameter slider with a Resolume-style modulation mode dropdown, mode settings and
/// an effective-value indicator. The slider always edits `baseValue`; the renderer applies
/// the modulation. The widget reports the full config through `onChange`.
class ModSlider : public QWidget {
    Q_OBJECT

public:
    explicit ModSlider(QWidget* parent = nullptr);

    void setLabel(const QString& text);
    void setDisplay(float multiplier, const QString& suffix);

    /// Range used by the slider; values are in config units (e.g. 0..1 for opacity).
    void setRange(float minimum, float maximum);

    /// Applies a config without emitting change signals.
    void setConfig(const core::ModConfig& config);
    core::ModConfig config() const { return config_; }

    void setOnChange(std::function<void(const core::ModConfig&)> callback);

    /// Live effective value from the modulation engine, for the badge.
    void setEffective(float value);

private:
    void rebuildSettings();
    void emitChange();
    void updateValueLabels();
    void applyBaseFromSlider(int sliderValue);
    void setMode(core::ModMode mode);

    QLabel* label_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* valueLabel_ = nullptr;
    QComboBox* modeBox_ = nullptr;
    QLabel* badge_ = nullptr;
    QLabel* effectiveLabel_ = nullptr;
    QVBoxLayout* settings_ = nullptr;

    core::ModConfig config_{};
    float minimum_ = 0.0f;
    float maximum_ = 1.0f;
    float displayScale_ = 1.0f;
    QString suffix_;
    float effective_ = 0.0f;
    bool updating_ = false;
    std::function<void(const core::ModConfig&)> onChange_;
};

} // namespace rona::ui
