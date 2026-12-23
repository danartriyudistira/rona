#pragma once

#include <QEvent>
#include <QLabel>
#include <QResizeEvent>

#include <algorithm>

namespace rona::ui {

/// A QLabel that never clips its text: it elides to the available width and puts the full
/// string in the tooltip. Useful for media metadata and parameter hints in narrow docks.
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget* parent = nullptr) : QLabel(parent) {
        setMinimumWidth(0);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    void setFullText(const QString& text) {
        fullText_ = text;
        setToolTip(text);
        updateElided();
    }

    QString fullText() const { return fullText_; }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        updateElided();
    }

    void changeEvent(QEvent* event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange ||
            event->type() == QEvent::Show)
            updateElided();
    }

private:
    void updateElided() {
        const int available = std::max(0, contentsRect().width());
        QLabel::setText(fontMetrics().elidedText(fullText_, Qt::ElideRight, available));
    }

    QString fullText_;
};

} // namespace rona::ui
