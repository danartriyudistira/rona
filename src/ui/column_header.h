#pragma once

#include <QWidget>

namespace rona::ui {

/// Column header: 21 px trigger strip above a 20 px name row, as measured in the
/// Resolume reference. Clicking it triggers the whole column.
class ColumnHeader : public QWidget {
    Q_OBJECT

public:
    explicit ColumnHeader(int column, QWidget* parent = nullptr);
    void setState(bool active, bool queued, bool selected);
    int column() const { return column_; }

signals:
    void triggered();
    void selected();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    int column_ = 0;
    bool active_ = false;
    bool queued_ = false;
    bool selected_ = false;
    bool hover_ = false;
    bool pressed_ = false;
};

} // namespace rona::ui
