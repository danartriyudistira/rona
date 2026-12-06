#pragma once

#include <QWidget>

struct obs_display;

namespace rona {

/// A native child window that libobs renders into, the standalone equivalent of
/// OBS's OBSQTDisplay. Paint is done by libobs on its graphics thread; Qt only owns
/// the window handle.
class PreviewDisplay : public QWidget {
    Q_OBJECT

public:
    explicit PreviewDisplay(QWidget* parent = nullptr);
    ~PreviewDisplay() override;

    /// The source to draw. Pass an obs_source_t*, or nullptr to draw nothing.
    void setSource(void* source);
    void* source() const { return source_; }

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void ensureDisplay();
    void releaseDisplay();
    static void drawCallback(void* param, uint32_t cx, uint32_t cy);

    obs_display* display_ = nullptr;
    void* source_ = nullptr;
};

} // namespace rona
