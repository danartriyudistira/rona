#pragma once

#include <QMainWindow>

namespace rona {

class PreviewDisplay;

/// Phase 0 shell: one libobs display showing a colour source, to prove that the
/// standalone host, the graphics module and a native Qt window work together.
class Phase0Window : public QMainWindow {
    Q_OBJECT

public:
    explicit Phase0Window(QWidget* parent = nullptr);
    ~Phase0Window() override;

private:
    PreviewDisplay* display_ = nullptr;
    void* source_ = nullptr;
};

} // namespace rona
