#pragma once

#include <QDialog>
#include <QHash>
#include <QString>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QProgressBar;
class QSpinBox;
class QTabWidget;
class QListWidget;
class QVBoxLayout;
class QWidget;

namespace rona::platform {
class AddonManager;
}

namespace rona::ui {

/// Machine-local preferences. Audio configures devices; Features combines Appearance,
/// core/additional feature toggles (3D Engine, MIDI DAW) and the future performance/plugin
/// area in one tab; Video configures Spout/Syphon output; Add-ons manages Blender-style
/// per-user add-on installs (download -> verify -> extract) without a system installer.
class PreferencesDialog : public QDialog {
public:
    explicit PreferencesDialog(
        QWidget* parent = nullptr,
        std::function<void(const QString&)> onThemeChanged = {},
        std::function<void(int, int)> onCanvasChanged = {},
        int canvasWidth = 1920, int canvasHeight = 1080,
        platform::AddonManager* addonManager = nullptr);

    void showAppearanceTab();

private:
    struct AddonRow {
        QWidget* card = nullptr;
        QLabel* icon = nullptr;
        QLabel* title = nullptr;
        QLabel* meta = nullptr;
        QLabel* description = nullptr;
        QLabel* details = nullptr;
        QLabel* installedPath = nullptr;
        QLabel* status = nullptr;
        QProgressBar* progressBar = nullptr;
        QPushButton* action = nullptr;
        QPushButton* toggle = nullptr;
        QPushButton* open = nullptr;
        QString lastMessage;
        int lastPercent = 0;
    };

    void buildAddonsPage();
    void rebuildAddonCards();
    void refreshAddonRow(const QString& id);
    void refreshAllAddonRows();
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
    QCheckBox* mainPanelPosition_ = nullptr;
    QComboBox* canvasPreset_ = nullptr;
    QSpinBox* canvasWidth_ = nullptr;
    QSpinBox* canvasHeight_ = nullptr;
    QLabel* canvasInfo_ = nullptr;

    platform::AddonManager* addonManager_ = nullptr;
    QWidget* addonsListHost_ = nullptr;
    QVBoxLayout* addonsListLayout_ = nullptr;
    QWidget* addonsPage_ = nullptr;
    QHash<QString, AddonRow> addonRows_;
};

} // namespace rona::ui
