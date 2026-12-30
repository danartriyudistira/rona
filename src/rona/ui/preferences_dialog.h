#pragma once

#include <QDialog>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QListWidget;
class QWidget;

namespace rona::ui {

/// Machine-local preferences. Audio configures devices; Features combines Appearance,
/// core/additional feature toggles (3D Engine, MIDI DAW) and the future performance/plugin
/// area in one tab; Video configures Spout/Syphon output.
class PreferencesDialog : public QDialog {
public:
    explicit PreferencesDialog(QWidget* parent = nullptr,
                               std::function<void(const QString&)> onThemeChanged = {},
                               std::function<void(int, int)> onCanvasChanged = {},
                               int canvasWidth = 1920, int canvasHeight = 1080);

    void showAppearanceTab();

private:
    void refreshDevices();
    void refreshThemeCombo(const QString& selectId = {});
    void refreshLatencyEstimate();
    void refreshSpoutStatus();
    void syncCanvasControlsFromPreset();
    void syncCanvasPresetFromSize();
    bool apply();

    std::function<void(const QString&)> onThemeChanged_;
    std::function<void(int, int)> onCanvasChanged_;
    int appliedCanvasWidth_ = 0;
    int appliedCanvasHeight_ = 0;
    QComboBox* themeBox_ = nullptr;
    QComboBox* backendBox_ = nullptr;
    QComboBox* monitorDevice_ = nullptr;
    QComboBox* asioDevice_ = nullptr;
    QListWidget* asioInputList_ = nullptr;
    QListWidget* asioOutputList_ = nullptr;
    QComboBox* asioSampleRate_ = nullptr;
    QComboBox* asioBufferFrames_ = nullptr;
    QComboBox* inputDevice_ = nullptr;
    QCheckBox* monitorInputs_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* monitoringState_ = nullptr;
    QLabel* latencyState_ = nullptr;

    QTabWidget* tabs_ = nullptr;
    QWidget* featuresPage_ = nullptr;
    QWidget* videoPage_ = nullptr;
    QCheckBox* stageOutputEnabled_ = nullptr;
    QLabel* stageOutputStatus_ = nullptr;
    QCheckBox* spoutEnabled_ = nullptr;
    QLineEdit* spoutName_ = nullptr;
    QLabel* spoutStatus_ = nullptr;
    QCheckBox* enable3D_ = nullptr;
    QCheckBox* timelineEditor_ = nullptr;
    QCheckBox* nodeEditor_ = nullptr;
    QCheckBox* midiDaw_ = nullptr;
    QComboBox* canvasPreset_ = nullptr;
    QSpinBox* canvasWidth_ = nullptr;
    QSpinBox* canvasHeight_ = nullptr;
    QLabel* canvasInfo_ = nullptr;
};

} // namespace rona::ui
