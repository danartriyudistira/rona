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
class QLineEdit;

namespace rona::ui {

/// MIME type used when dragging an entry from the Sources browser onto a clip cell.
inline constexpr char kSourceMimeType[] = "application/x-rona-source";

/// One 88 x 88 clip cell: 88 x 68 thumbnail above a 20 px title bar at the bottom.
/// Custom painted so the hit regions and the measured geometry stay exact.
class ClipCell : public QWidget {
    Q_OBJECT

public:
    explicit ClipCell(QWidget* parent = nullptr);

    void setClip(bool hasClip, const QString& name, const QString& kind,
                 const QPixmap& thumbnail);
    void setState(bool active, bool queued, bool preview, bool selected, bool error);
    void setDimmed(bool dimmed);
    void setColorTag(int color);

signals:
    void playClicked();
    void previewClicked();
    void menuRequested(const QPoint& globalPos);
    void triggerPressed();
    void triggerReleased();
    void filesDropped(const QStringList& paths);
    void sourceDropped(const QString& id);
    void renameSubmitted(const QString& name);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Region { None, Thumbnail, Title };
    Region regionAt(const QPoint& point) const;
    void startRename();
    void finishRename();
    void updateTooltip();

    bool hasClip_ = false;
    bool active_ = false;
    bool queued_ = false;
    bool preview_ = false;
    bool selected_ = false;
    bool error_ = false;
    bool dimmed_ = false;
    bool dropActive_ = false;
    bool hover_ = false;
    bool pressed_ = false;
    bool renaming_ = false;
    int colorTag_ = 0;
    QString name_;
    QString kind_;
    QPixmap thumbnail_;
    QLineEdit* nameEdit_ = nullptr;
};

} // namespace rona::ui
