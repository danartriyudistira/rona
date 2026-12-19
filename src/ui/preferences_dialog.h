#pragma once

#include <QDialog>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QListWidget;
class QWidget;

class QNetworkReply;

namespace rona::ui {

/// Machine-local preferences. Audio is the first section; Appearance lets the user switch
/// application themes (default: Resolume Arena); Plugins owns the bundled Cables Standalone flow.
class PreferencesDialog : public QDialog {
public:
    explicit PreferencesDialog(QWidget* parent = nullptr,
                               std::function<void(const QString&)> onThemeChanged = {});

    void showPluginsTab();
    void showAppearanceTab();

private:
    void refreshDevices();
    void refreshSpoutStatus();
    bool apply();
    void refreshPluginPage();
    void setCablesEnabled(bool enabled);
    void downloadCables();

    std::function<void(const QString&)> onThemeChanged_;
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

    QTabWidget* tabs_ = nullptr;
    QWidget* appearancePage_ = nullptr;
    QWidget* videoPage_ = nullptr;
    QCheckBox* spoutEnabled_ = nullptr;
    QLineEdit* spoutName_ = nullptr;
    QLabel* spoutStatus_ = nullptr;
    QWidget* pluginsPage_ = nullptr;
    QLabel* pluginTitle_ = nullptr;
    QLabel* pluginState_ = nullptr;
    QLabel* pluginDetail_ = nullptr;
    QLabel* pluginError_ = nullptr;
    QProgressBar* pluginProgress_ = nullptr;
    QPushButton* pluginEnable_ = nullptr;
    QPushButton* pluginDisable_ = nullptr;
    QPushButton* pluginRemove_ = nullptr;
    QPushButton* pluginReveal_ = nullptr;
    QPushButton* pluginCancel_ = nullptr;
};

} // namespace rona::ui
