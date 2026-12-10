#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QWidget;

class QNetworkReply;

namespace rona::ui {

/// Machine-local preferences. Audio is the first section; Plugins owns the bundled
/// Cables Standalone download/enable flow.
class PreferencesDialog : public QDialog {
public:
    explicit PreferencesDialog(QWidget* parent = nullptr);

    void showPluginsTab();

private:
    void refreshDevices();
    bool apply();
    void refreshPluginPage();
    void setCablesEnabled(bool enabled);
    void downloadCables();

    QComboBox* monitorDevice_ = nullptr;
    QComboBox* inputDevice_ = nullptr;
    QCheckBox* monitorInputs_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* monitoringState_ = nullptr;

    QTabWidget* tabs_ = nullptr;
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
