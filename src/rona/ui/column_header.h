#pragma once

#include <QPoint>
#include <QString>
#include <QWidget>

namespace rona::ui {

/// Column header: 21 px trigger strip above a 20 px name row, as measured in the
/// Resolume reference. Clicking it triggers the whole column; right-clicking opens the
/// column menu; double-clicking the name row renames the column.
class ColumnHeader : public QWidget {
    Q_OBJECT

public:
    explicit ColumnHeader(int column, QWidget* parent = nullptr);
    void setState(bool active, bool queued, bool selected);
    void setName(const QString& name);
    int column() const { return column_; }

signals:
    void triggered();
    void selected();
    void menuRequested(const QPoint& globalPos);
    void renameRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    int column_ = 0;
    QString name_;
    bool active_ = false;
    bool queued_ = false;
    bool selected_ = false;
    bool hover_ = false;
    bool pressed_ = false;
};

} // namespace rona::ui
