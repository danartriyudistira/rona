#pragma once

#include <QImage>
#include <QWidget>

#include "stage_mapping/types.h"

class QScreen;

namespace rona::stage {

/// Clean live output for one mapped display. Top-level and independent from any editor
/// layout so closing/hiding the editor (or RONA's UI) never darkens the output; if frames
/// stop arriving it keeps painting the last held frame.
class StageOutputWindow : public QWidget {
public:
    explicit StageOutputWindow(uint64_t displayId, QWidget* parent = nullptr);
    ~StageOutputWindow() override = default;

    uint64_t displayId() const { return displayId_; }
    void setStageFrame(Image frame);
    void clearFrame();
    void openOnScreen(QScreen* screen, bool fullscreen);
    void setDisplayName(const QString& name);

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    uint64_t displayId_ = 0;
    QImage image_;
    bool fullscreen_ = false;
};

} // namespace rona::stage
