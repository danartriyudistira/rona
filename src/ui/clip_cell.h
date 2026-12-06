#pragma once

#include <QPoint>
#include <QPixmap>
#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;

namespace rona::ui {

/// One clip cell: a thumbnail hit target (play) above a title bar hit target (preview),
/// with a kind badge, playing dot and queued badge.
class ClipCell : public QWidget {
    Q_OBJECT

public:
    explicit ClipCell(QWidget* parent = nullptr);

    void setClip(bool hasClip, const QString& name, const QString& kind,
                 const QPixmap& thumbnail);
    void setState(bool active, bool queued, bool preview, bool selected, bool error);

signals:
    void playClicked();
    void previewClicked();
    void menuRequested(const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyStyle();

    QPushButton* thumb_ = nullptr;
    QPushButton* title_ = nullptr;
    QLabel* badge_ = nullptr;
    QLabel* dot_ = nullptr;
    QLabel* queueBadge_ = nullptr;
    QLabel* previewHint_ = nullptr;

    bool hasClip_ = false;
    bool active_ = false;
    bool queued_ = false;
    bool preview_ = false;
    bool selected_ = false;
    bool error_ = false;
    QString kind_;
};

} // namespace rona::ui
