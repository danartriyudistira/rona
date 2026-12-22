#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <cstdint>
#include <functional>
#include <vector>

class QCheckBox;
class QLabel;
class QPushButton;

namespace rona {
class PreviewDisplay;
}

namespace rona::ui {

/// A separate window that draws an OBS source and forwards mouse and keyboard input to it,
/// like OBS's "Interact" window. Used for browser sources.
///
/// It can also record the pointer as an automation take: move, clicks and wheel are
/// stored with timestamps and handed to the clip as a looping virtual-mouse animation.
class InteractWindow : public QDialog {
    Q_OBJECT

public:
    /// Takes ownership of the reference in `source` (from render::acquireSource).
    /// `onRecorded` receives the take as JSON; `startRecording` arms recording at once.
    InteractWindow(QWidget* parent, void* source, const QString& title,
                   std::function<void(const std::string&)> onRecorded = {},
                   bool startRecording = false, uint64_t clipId = 0);
    ~InteractWindow() override;

private:
    void armRecording(bool on);
    void updateStatus();

    PreviewDisplay* view_ = nullptr;
    void* source_ = nullptr;
    std::function<void(const std::string&)> onRecorded_;

    QPushButton* recordButton_ = nullptr;
    QPushButton* clearButton_ = nullptr;
    QLabel* status_ = nullptr;
    QElapsedTimer timer_;
    bool recording_ = false;
    std::vector<std::string> events_;
    double lastTime_ = 0.0;
};

} // namespace rona::ui
