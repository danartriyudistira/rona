#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;

namespace rona::ui {

/// Machine-local preferences. Audio is the first section; MIDI, content roots and plugin
/// paths will live here as they are wired.
class PreferencesDialog : public QDialog {
public:
    explicit PreferencesDialog(QWidget* parent = nullptr);

private:
    void refreshDevices();
    bool apply();

    QComboBox* monitorDevice_ = nullptr;
    QComboBox* inputDevice_ = nullptr;
    QCheckBox* monitorInputs_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* monitoringState_ = nullptr;
};

} // namespace rona::ui
