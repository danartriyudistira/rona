#pragma once

#include <QPoint>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QWidget>

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
class QPushButton;

namespace rona::ui {

/// MIME type used when dragging an entry from the Sources browser onto a clip cell.
inline constexpr char kSourceMimeType[] = "application/x-rona-source";

/// One clip cell: a thumbnail hit target (play) above a title bar hit target (preview),
/// with a kind badge, playing dot and queued badge.
class ClipCell : public QWidget {
    Q_OBJECT

public:
    explicit ClipCell(QWidget* parent = nullptr);

    void setClip(bool hasClip, const QString& name, const QString& kind,
                 const QPixmap& thumbnail);
    void setState(bool active, bool queued, bool preview, bool selected, bool error);
    void setColorTag(int color);

signals:
    void playClicked();
    void previewClicked();
    void menuRequested(const QPoint& globalPos);
    /// Piano trigger style: press starts, release stops.
    void triggerPressed();
    void triggerReleased();
    /// Local files dropped onto this cell.
    void filesDropped(const QStringList& paths);
    /// A source type dragged from the Sources browser and dropped on this (empty) cell.
    void sourceDropped(const QString& id);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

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
    bool dropActive_ = false;
    int colorTag_ = 0;
    QString kind_;
};

} // namespace rona::ui
