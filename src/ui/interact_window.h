#pragma once

#include <QDialog>

namespace rona {
class PreviewDisplay;
}

namespace rona::ui {

/// A separate window that draws an OBS source and forwards mouse and keyboard input to it,
/// like OBS's "Interact" window. Used for browser sources.
class InteractWindow : public QDialog {
    Q_OBJECT

public:
    /// Takes ownership of the reference in `source` (from render::acquireSource).
    InteractWindow(QWidget* parent, void* source, const QString& title);
    ~InteractWindow() override;

private:
    PreviewDisplay* view_ = nullptr;
    void* source_ = nullptr;
};

} // namespace rona::ui
