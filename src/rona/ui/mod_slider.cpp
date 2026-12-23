#include "rona/ui/mod_slider.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <cmath>

#include "rona/platform/external_control.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

const char* modeLabel(core::ModMode mode) {
    switch (mode) {
    case core::ModMode::Basic: return "Basic";
    case core::ModMode::Timeline: return "Timeline";
    case core::ModMode::BpmSync: return "BPM Sync";
    case core::ModMode::Envelope: return "Envelope";
    case core::ModMode::ExternalFft: return "External FFT";
    case core::ModMode::CompositionFft: return "Composition FFT";
    case core::ModMode::ClipFft: return "Clip FFT";
    case core::ModMode::Dashboard: return "Dashboard";
    case core::ModMode::ExternalControl: return "MIDI / OSC / DMX";
    case core::ModMode::ClipPosition: return "Clip Position";
    case core::ModMode::CrossfaderPhase: return "CrossFader Phase";
    }
    return "Basic";
}

const char* kShapeLabels[] = {"Sine", "Saw", "Triangle", "Square", "Random"};
const char* kEnvelopeLabels[] = {"AR", "ADSR"};
const char* kExternalLabels[] = {"MIDI CC", "OSC", "DMX"};

QLabel* smallLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    ui::applyStoredStyle(label, QStringLiteral("color:#8E8E93;font-size:10px;"));
    return label;
}

/// Custom-painted gear icon (8 teeth + center ring) so it renders crisp on every font setup.
QIcon paintGearIcon(const QColor& color) {
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPen pen(color, 1.45);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    const QPointF c(7.0, 7.0);
    painter.drawEllipse(c, 2.7, 2.7);
    for (int i = 0; i < 8; ++i) {
        const double a = i * 3.14159265358979323846 / 4.0;
        painter.drawLine(QPointF(c.x() + std::cos(a) * 3.4, c.y() + std::sin(a) * 3.4),
                         QPointF(c.x() + std::cos(a) * 5.2, c.y() + std::sin(a) * 5.2));
    }
    return QIcon(pixmap);
}

const QIcon& gearIcon(const QColor& color) {
    static QColor s_cachedAccentColor;
    static QIcon s_cachedAccentIcon;
    static const QIcon kBright = paintGearIcon(ui::themedColor("#E8E8EC"));
    static const QIcon kDim = paintGearIcon(ui::themedColor("#9A9AA2"));
    if (color == ui::themedColor("#E8E8EC")) return kBright;
    if (color == ui::themedColor("#9A9AA2")) return kDim;
    if (color != s_cachedAccentColor || s_cachedAccentIcon.isNull()) {
        s_cachedAccentColor = color;
        s_cachedAccentIcon = paintGearIcon(color);
    }
    return s_cachedAccentIcon;
}

/// Resolume-style accent dot indicator for the active slider type in the popup menu.
QIcon modeDotIcon(bool active) {
    QPixmap pixmap(12, 12);
    pixmap.fill(Qt::transparent);
    if (active) {
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(token("accent"));
        painter.drawEllipse(QPointF(6.0, 6.0), 3.6, 3.6);
    }
    return QIcon(pixmap);
}

/// Removes every widget under a layout tree. Rows in the modulation drawer are nested
/// QHBoxLayouts whose widgets are parented to the ModSlider, so deleting only the layout
/// items (or only top-level widgets) would leave the old controls visible on top of the
/// new mode's controls after a rebuild.
void clearLayoutTree(QLayout* layout) {
    if (!layout) return;
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        } else if (QLayout* child = item->layout()) {
            clearLayoutTree(child);
        }
        delete item;
    }
}

} // namespace

/// The compact slider bar: dark track, fill up to base, draggable range handles and a
/// real-time needle for the effective value.
class ParamSliderBar : public QWidget {
public:
    explicit ParamSliderBar(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(20);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    std::function<void(float)> onBaseChanged;
    std::function<void(float, float)> onRangeChanged;
    std::function<void()> onReset;

    void setRangeLimits(float minimum, float maximum) {
        if (std::fabs(minimum_ - minimum) < 1e-6f && std::fabs(maximum_ - maximum) < 1e-6f)
            return;
        minimum_ = minimum;
        maximum_ = maximum;
        update();
    }
    void setBase(float value) {
        if (std::fabs(base_ - value) < 1e-5f) return;
        base_ = value;
        update();
    }
    void setEffective(float value) {
        if (std::fabs(effective_ - value) < 1e-5f) return;
        effective_ = value;
        if (showNeedle_) update();
    }
    void setRangeHandles(float low, float high) {
        float nextLow = std::clamp(low, minimum_, maximum_);
        float nextHigh = std::clamp(high, minimum_, maximum_);
        if (nextLow > nextHigh) std::swap(nextLow, nextHigh);
        if (std::fabs(handleLow_ - nextLow) < 1e-5f && std::fabs(handleHigh_ - nextHigh) < 1e-5f)
            return;
        handleLow_ = nextLow;
        handleHigh_ = nextHigh;
        update();
    }
    void setShowRange(bool show) {
        if (showRange_ == show) return;
        showRange_ = show;
        update();
    }
    void setShowNeedle(bool show) {
        if (showNeedle_ == show) return;
        showNeedle_ = show;
        update();
    }
    void setLabel(const QString& label) {
        if (label_ == label) return;
        label_ = label;
        update();
    }
    /// Momentary button look: the whole bar is the hit area, filled while pressed.
    void setTrigger(bool enabled) {
        trigger_ = enabled;
        setCursor(enabled ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    float handleLow() const { return handleLow_; }
    float handleHigh() const { return handleHigh_; }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF track(1.0, 1.0, width() - 2.0, height() - 2.0);
        // Resolume parameter bar: near-black rounded track, a dark grey filled segment and a
        // mint marker at the value. The accent is the marker, not the fill.
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor("#141414"));
        painter.drawRoundedRect(track, 3.0, 3.0);

        if (trigger_) {
            // A held (Basic) trigger reads from base; a modulated trigger shows the
            // live effective value so Timeline/BPM/Envelope sweeps are visible.
            const float shown = showNeedle_ ? effective_ : base_;
            // A held trigger reads as pressed: the whole body lights up.
            if (shown > minimum_ + 0.001f) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(ui::themedColor(QColor(128, 255, 210, 180)));
                painter.drawRoundedRect(track.adjusted(1.0, 1.0, -1.0, -1.0), 3.0, 3.0);
            }
            painter.setPen(shown > minimum_ + 0.001f ? ui::themedColor("#0B1210") : ui::themedColor("#8E8E93"));
            QFont font = painter.font();
            font.setPixelSize(11);
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(track, Qt::AlignCenter, label_);
            return;
        }

        const double span = std::max(0.0001, static_cast<double>(maximum_ - minimum_));
        const double baseRatio =
            std::clamp((base_ - minimum_) / span, 0.0, 1.0);
        QRectF fill = track.adjusted(1.0, 1.0, -1.0, -1.0);
        fill.setWidth((track.width() - 2.0) * baseRatio);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor("#2C2C2C"));
        painter.drawRoundedRect(fill, 2.5, 2.5);
        const double baseX = track.left() + track.width() * baseRatio;
        painter.setPen(QPen(token("accent"), 3.0));
        painter.drawLine(QPointF(baseX, track.top() + 2.0),
                         QPointF(baseX, track.bottom() - 2.0));

        if (!label_.isEmpty()) {
            QFont font = painter.font();
            font.setPixelSize(10);
            font.setBold(false);
            painter.setFont(font);
            painter.setPen(ui::themedColor("#8E8E93"));
            painter.drawText(track.adjusted(8.0, 0.0, -8.0, 0.0),
                             Qt::AlignLeft | Qt::AlignVCenter, label_);
        }

        if (showRange_) {
            const double lowX = track.left() + track.width() * (handleLow_ - minimum_) / span;
            const double highX =
                track.left() + track.width() * (handleHigh_ - minimum_) / span;
            painter.setPen(QPen(ui::themedColor("#8E8E93"), 1.0));
            painter.drawLine(QPointF(lowX, track.top() + 2.0),
                             QPointF(lowX, track.bottom() - 2.0));
            painter.drawLine(QPointF(highX, track.top() + 2.0),
                             QPointF(highX, track.bottom() - 2.0));
            painter.setBrush(ui::themedColor("#8E8E93"));
            painter.setPen(Qt::NoPen);
            QPolygonF lowHandle;
            lowHandle << QPointF(lowX - 3.0, track.top() + 1.0)
                      << QPointF(lowX + 3.0, track.top() + 1.0)
                      << QPointF(lowX, track.top() + 6.0);
            painter.drawPolygon(lowHandle);
            QPolygonF highHandle;
            highHandle << QPointF(highX - 3.0, track.bottom() - 1.0)
                       << QPointF(highX + 3.0, track.bottom() - 1.0)
                       << QPointF(highX, track.bottom() - 6.0);
            painter.drawPolygon(highHandle);
        }

        if (showNeedle_) {
            const double ratio =
                std::clamp((effective_ - minimum_) / span, 0.0, 1.0);
            const double x = track.left() + track.width() * ratio;
            // Modulation feedback: a thin live line along the bottom plus the needle.
            QRectF live(track.left() + 1.0, track.bottom() - 2.0,
                        (track.width() - 2.0) * ratio, 1.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(token("accent"));
            painter.drawRect(live);
            painter.setPen(QPen(ui::themedColor("#FFFFFF"), 1.0));
            painter.drawLine(QPointF(x, track.top() + 2.0),
                             QPointF(x, track.bottom() - 2.0));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        // Right-click anywhere on the track resets to the default value, matching Node Editor
        // and Resolume parameter sliders.
        if (event->button() == Qt::RightButton) {
            if (onReset) onReset();
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        if (trigger_) {
            drag_ = DragBase;
            base_ = maximum_;
            if (onBaseChanged) onBaseChanged(base_);
            update();
            return;
        }
        const double span = std::max(0.0001, static_cast<double>(maximum_ - minimum_));
        const double lowX = width() * (handleLow_ - minimum_) / span;
        const double highX = width() * (handleHigh_ - minimum_) / span;
        const double x = event->position().x();
        dragStartX_ = x;

        if (showRange_ && std::fabs(x - lowX) < 7.0 && handleLow_ < handleHigh_) {
            drag_ = DragLow;
            dragStartValue_ = handleLow_;
        } else if (showRange_ && std::fabs(x - highX) < 7.0 &&
                   handleLow_ < handleHigh_) {
            drag_ = DragHigh;
            dragStartValue_ = handleHigh_;
        } else {
            drag_ = DragBase;
            applyBase(x);
            dragStartValue_ = base_;
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (drag_ == DragNone) return;
        if (trigger_) return; // a trigger does not scrub
        const double x = event->position().x();
        const double span = std::max(0.0001, static_cast<double>(maximum_ - minimum_));
        const double barW = std::max(1.0, static_cast<double>(width()));
        const bool fine = (event->modifiers() & Qt::ShiftModifier) != 0;
        if (drag_ == DragBase) {
            if (fine) {
                const double deltaRatio = ((x - dragStartX_) / barW) * 0.15;
                base_ = std::clamp(
                    dragStartValue_ + static_cast<float>(span * deltaRatio),
                    minimum_, maximum_);
                if (onBaseChanged) onBaseChanged(base_);
                update();
            } else {
                applyBase(x);
                dragStartX_ = x;
                dragStartValue_ = base_;
            }
            return;
        }
        const double ratio = std::clamp(x / barW, 0.0, 1.0);
        float value = minimum_ + static_cast<float>(span * ratio);
        if (drag_ == DragLow) {
            handleLow_ = std::min(value, handleHigh_);
            if (onRangeChanged) onRangeChanged(handleLow_, handleHigh_);
        } else {
            handleHigh_ = std::max(value, handleLow_);
            if (onRangeChanged) onRangeChanged(handleLow_, handleHigh_);
        }
        update();
    }

    void mouseReleaseEvent(QMouseEvent*) override {
        drag_ = DragNone;
        if (!trigger_) return;
        base_ = minimum_;
        if (onBaseChanged) onBaseChanged(base_);
        update();
    }

    void leaveEvent(QEvent*) override {
        // Sliding off the button must not leave it held down.
        if (!trigger_ || drag_ == DragNone) return;
        drag_ = DragNone;
        base_ = minimum_;
        if (onBaseChanged) onBaseChanged(base_);
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onReset) onReset();
    }

private:
    enum Drag { DragNone, DragBase, DragLow, DragHigh };

    void applyBase(double x) {
        const double span = std::max(0.0001, static_cast<double>(maximum_ - minimum_));
        const double ratio = std::clamp(x / std::max(1.0, static_cast<double>(width())),
                                        0.0, 1.0);
        base_ = minimum_ + static_cast<float>(span * ratio);
        if (onBaseChanged) onBaseChanged(base_);
        update();
    }

    float minimum_ = 0.0f;
    float maximum_ = 1.0f;
    float base_ = 0.0f;
    float effective_ = 0.0f;
    float handleLow_ = 0.0f;
    float handleHigh_ = 1.0f;
    bool showRange_ = false;
    bool showNeedle_ = false;
    bool trigger_ = false;
    int drag_ = DragNone;
    double dragStartX_ = 0.0;
    float dragStartValue_ = 0.0f;
    QString label_;
};

namespace {

/// Small envelope preview used inside the modulation drawer.
class EnvelopeCurve : public QWidget {
public:
    explicit EnvelopeCurve(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(38);
        setMinimumWidth(120);
    }

    void setConfig(const core::ModConfig& config) {
        config_ = config;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QRectF area = rect().adjusted(1, 1, -1, -1);
        painter.setPen(QPen(ui::themedColor("#26262A"), 1.0));
        painter.setBrush(ui::themedColor("#0C0C0E"));
        painter.drawRoundedRect(area, 3.0, 3.0);

        const double total = std::max(0.01, static_cast<double>(config_.attack) +
                                                 config_.decay + config_.release);
        QPainterPath path;
        const int steps = 80;
        for (int i = 0; i <= steps; ++i) {
            const double t = total * i / steps;
            const double value = core::envelopeValue(config_, t);
            const QPointF point(area.left() + area.width() * i / steps,
                                area.bottom() - area.height() * value);
            if (i == 0)
                path.moveTo(point);
            else
                path.lineTo(point);
        }
        painter.setPen(QPen(token("accent"), 1.5));
        painter.drawPath(path);
    }

private:
    core::ModConfig config_{};
};

/// Three-band level display for FFT modes. Values are supplied by the host once an FFT
/// source is wired; until then it shows an idle frame.
class BandMeter : public QWidget {
public:
    explicit BandMeter(QWidget* parent = nullptr) : QWidget(parent) { setFixedHeight(16); }

    void setLevels(const std::array<float, 3>& levels) {
        if (std::fabs(levels_[0] - levels[0]) < 0.002f &&
            std::fabs(levels_[1] - levels[1]) < 0.002f &&
            std::fabs(levels_[2] - levels[2]) < 0.002f) {
            return;
        }
        levels_ = levels;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const int gap = 3;
        const double barWidth = (width() - gap * 2.0) / 3.0;
        for (int i = 0; i < 3; ++i) {
            const QRectF bar(i * (barWidth + gap), 1.0, barWidth, height() - 2.0);
            painter.setPen(QPen(ui::themedColor("#26262A"), 1.0));
            painter.setBrush(ui::themedColor("#101012"));
            painter.drawRoundedRect(bar, 2.0, 2.0);
            const double level = std::clamp(static_cast<double>(levels_[i]), 0.0, 1.0);
            QRectF fill = bar.adjusted(1, 1, -1, -1);
            fill.setWidth(fill.width() * level);
            painter.setPen(Qt::NoPen);
            painter.setBrush(token("accent"));
            painter.drawRoundedRect(fill, 2.0, 2.0);
        }
    }

private:
    std::array<float, 3> levels_{0.0f, 0.0f, 0.0f};
};

/// Bipolar amount bar (-100%..+100%) for modulation depth. Negative amounts invert the
/// modulation direction. Double-click resets to +100%.
class AmountBar : public QWidget {
public:
    explicit AmountBar(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(18);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    std::function<void(float)> onChanged;

    void setValue(float value) {
        value_ = std::clamp(value, -1.0f, 1.0f);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF track(0.0, 0.0, width(), height());
        painter.setPen(QPen(ui::themedColor("#26262A"), 1.0));
        painter.setBrush(ui::themedColor("#101012"));
        painter.drawRoundedRect(track.adjusted(0.5, 0.5, -0.5, -0.5), 3.0, 3.0);

        const double center = track.center().x();
        const double x = center + track.width() * 0.5 * value_;
        QRectF fill(std::min(center, x), 1.0, std::fabs(x - center),
                    track.height() - 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor(QColor(79, 230, 218, 120)));
        painter.drawRect(fill);
        painter.setPen(QPen(ui::themedColor("#8E8E93"), 1.0));
        painter.drawLine(QPointF(center, 1.0), QPointF(center, track.height() - 1.0));

        painter.setPen(ui::themedColor("#D8D8DC"));
        QFont font = painter.font();
        font.setPixelSize(9);
        painter.setFont(font);
        painter.drawText(track.adjusted(4.0, 0.0, -6.0, 0.0),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QStringLiteral("%1%2%")
                             .arg(value_ > 0.0f ? QStringLiteral("+") : QString())
                             .arg(std::lround(value_ * 100.0f)));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) apply(event->position().x());
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (event->buttons() & Qt::LeftButton) apply(event->position().x());
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        value_ = 1.0f;
        update();
        if (onChanged) onChanged(value_);
    }

private:
    void apply(double x) {
        value_ = std::clamp(static_cast<float>(
                                x / std::max(1.0, static_cast<double>(width())) * 2.0 - 1.0),
                            -1.0f, 1.0f);
        update();
        if (onChanged) onChanged(value_);
    }

    float value_ = 1.0f;
};

} // namespace

ModSlider::ModSlider(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_Hover, true);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(2);

    auto* row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);

    // Resolume-style hover gear on the far left of the parameter row: invisible when idle
    // in Basic mode, revealed on hover (or highlighted in mint when a modulation mode is
    // active). Clicking it opens the Slider Type popup directly.
    gearButton_ = new QToolButton(this);
    gearButton_->setFixedSize(16, 20);
    gearButton_->setIconSize(QSize(13, 13));
    gearButton_->setCursor(Qt::PointingHandCursor);
    gearButton_->setToolTip(QStringLiteral("Slider type (modulation mode)"));
    row->addWidget(gearButton_);

    titleLabel_ = new QLabel(this);
    titleLabel_->setFixedWidth(56);
    titleLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(titleLabel_, QStringLiteral("color:#D8D8DC;font-size:10px;padding-right:2px;"));
    titleLabel_->setVisible(false);
    row->addWidget(titleLabel_);

    valueEdit_ = new QLineEdit(this);
    valueEdit_->setReadOnly(true);
    valueEdit_->setFixedWidth(54);
    valueEdit_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui::applyStoredStyle(valueEdit_, QStringLiteral(
        "QLineEdit{border:none;background:transparent;color:#E8E8EC;font-size:10px;"
        "padding:0 2px;}"
        "QLineEdit:hover{background:#1A1A1A;color:#FFFFFF;border-radius:2px;}"
        "QLineEdit:focus{background:#101012;color:#F2F2F7;border:1px solid #80FFD2;"
        "border-radius:2px;}"));
    valueEdit_->setToolTip(QStringLiteral("Double-click to type a value"));
    valueEdit_->installEventFilter(this);
    connect(valueEdit_, &QLineEdit::editingFinished, this, [this] {
        if (!editing_) return;
        editing_ = false;
        valueEdit_->setReadOnly(true);
        QString text = valueEdit_->text();
        if (!suffix_.isEmpty()) text.remove(suffix_);
        text = text.trimmed();
        bool ok = false;
        const double parsed = text.toDouble(&ok);
        if (ok) setBase(static_cast<float>(parsed / displayScale_), true);
        updateValueText();
    });
    row->addWidget(valueEdit_);

    auto makeNudge = [this, row](const QString& text, float direction, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setFixedSize(15, 20);
        button->setText(text);
        button->setToolTip(tip);
        ui::applyStoredStyle(button, QStringLiteral(
            "QToolButton{border:none;background:transparent;color:#C8C8CC;"
            "font-size:11px;font-weight:600;padding:0;}"
            "QToolButton:hover{background:#1E1E1E;color:#80FFD2;border-radius:2px;}"));
        connect(button, &QToolButton::clicked, this, [this, direction] {
            const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
            const float factor = (mods & Qt::ShiftModifier)     ? 0.1f
                                 : (mods & Qt::ControlModifier) ? 10.0f
                                                                : 1.0f;
            setBase(config_.base + direction * step_ * factor, true);
        });
        row->addWidget(button);
        return button;
    };
    minusButton_ = makeNudge(QStringLiteral("\u2212"), -1.0f, QStringLiteral("Decrease"));
    plusButton_ = makeNudge(QStringLiteral("+"), 1.0f, QStringLiteral("Increase"));

    bar_ = new ParamSliderBar(this);
    row->addWidget(bar_, 1);

    resetButton_ = new QToolButton(this);
    resetButton_->setFixedSize(16, 20);
    resetButton_->setText(QStringLiteral("R"));
    resetButton_->setToolTip(QStringLiteral("Reset to default"));
    ui::applyStoredStyle(resetButton_, QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#6E6E73;font-size:10px;}"
        "QToolButton:hover{color:#80FFD2;}"));
    row->addWidget(resetButton_);

    outer->addLayout(row);

    drawer_ = new QWidget(this);
    auto* drawerLayout = new QVBoxLayout(drawer_);
    drawerLayout->setContentsMargins(20, 4, 0, 6);
    drawerLayout->setSpacing(4);

    auto* header = new QHBoxLayout();
    header->setSpacing(5);
    modeButton_ = new QToolButton(drawer_);
    modeButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    modeButton_->setMinimumHeight(20);
    modeButton_->setCursor(Qt::PointingHandCursor);
    modeButton_->setText(QStringLiteral("Basic  \u25be"));
    header->addWidget(modeButton_, 1);
    polarityButton_ = new QToolButton(drawer_);
    polarityButton_->setFixedSize(24, 20);
    polarityButton_->setText(QStringLiteral("+/-"));
    polarityButton_->setToolTip(QStringLiteral("Bipolar / unipolar"));
    ui::applyStoredStyle(polarityButton_, QStringLiteral(
        "QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#D8D8DC;font-size:10px;}QToolButton:hover{color:#80FFD2;}"));
    header->addWidget(polarityButton_);
    drawerLayout->addLayout(header);

    body_ = new QVBoxLayout();
    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(3);
    drawerLayout->addLayout(body_);
    outer->addWidget(drawer_);

    // Clicking the left gear opens the Resolume-style Slider Type popup menu.
    connect(gearButton_, &QToolButton::clicked, this, [this] { showModeMenu(gearButton_); });
    connect(resetButton_, &QToolButton::clicked, this, [this] {
        setBase(defaultValue_, true);
    });
    connect(modeButton_, &QToolButton::clicked, this, [this] { showModeMenu(modeButton_); });
    connect(polarityButton_, &QToolButton::clicked, this, [this] {
        config_.polarity = config_.polarity == core::ModPolarity::Bipolar
                               ? core::ModPolarity::Unipolar
                               : core::ModPolarity::Bipolar;
        polarityButton_->setText(config_.polarity == core::ModPolarity::Bipolar
                                     ? QStringLiteral("+/-")
                                     : QStringLiteral("+"));
        emitChange();
    });
    bar_->onBaseChanged = [this](float value) {
        if (!updating_) setBase(value, true);
    };
    bar_->onRangeChanged = [this](float low, float high) {
        if (!updating_) setRangeHandles(low, high);
    };
    bar_->onReset = [this] { setBase(defaultValue_, true); };

    setConfig(config_);
    installWheelGuards();
}

void ModSlider::setTrigger(bool enabled) {
    trigger_ = enabled;
    if (!enabled) return;
    titleLabel_->setVisible(false);
    valueEdit_->setVisible(false);
    minusButton_->setVisible(false);
    plusButton_->setVisible(false);
    resetButton_->setVisible(false);
    bar_->setLabel(paramName_);
    bar_->setTrigger(true);
    bar_->setShowNeedle(false);
    bar_->setShowRange(false);
    bar_->setMinimumHeight(26);
}

void ModSlider::installWheelGuards() {
    // Controls created inside the drawer after a mode change are not covered by the
    // inspector's initial filter pass, so guard them here.
    for (QWidget* widget : findChildren<QWidget*>())
        widget->installEventFilter(this);
}

void ModSlider::setLabel(const QString& text) {
    paramName_ = text;
    if (trigger_) {
        titleLabel_->setVisible(false);
        bar_->setLabel(text);
        return;
    }
    // Fit parameter names instead of cutting them off at a fixed 56 px. Common names share
    // one 88 px column for alignment; longer catalog labels get the width they need (capped
    // so the slider stays usable), with elision + tooltip as the final fallback.
    titleLabel_->ensurePolished();
    const QFontMetrics fm = titleLabel_->fontMetrics();
    const int textWidth = fm.horizontalAdvance(text);
    const int labelWidth = std::clamp(textWidth + 6, 88, 170);
    titleLabel_->setFixedWidth(labelWidth);
    titleLabel_->setText(textWidth > labelWidth - 4
                             ? fm.elidedText(text, Qt::ElideRight, labelWidth - 4)
                             : text);
    titleLabel_->setToolTip(text);
    titleLabel_->setVisible(!text.isEmpty());
    bar_->setLabel(QString());
}

void ModSlider::setDisplay(float multiplier, const QString& suffix) {
    displayScale_ = multiplier <= 0.0f ? 1.0f : multiplier;
    suffix_ = suffix;
    updateValueText();
}

void ModSlider::setRange(float minimum, float maximum) {
    minimum_ = minimum;
    maximum_ = maximum;
    step_ = (maximum_ - minimum_) > 10.0f ? 1.0f : 0.01f;
    if (config_.min == 0.0f && config_.max == 1.0f) {
        config_.min = minimum;
        config_.max = maximum;
    }
    if (config_.modMin == 0.0f && config_.modMax == 1.0f &&
        (minimum != 0.0f || maximum != 1.0f)) {
        config_.modMin = minimum;
        config_.modMax = maximum;
    }
    bar_->setRangeLimits(minimum_, maximum_);
    bar_->setRangeHandles(config_.modMin, config_.modMax);
    updateValueText();
}

void ModSlider::setStep(float step) { step_ = std::max(0.0001f, std::fabs(step)); }

void ModSlider::setDefaultValue(float value) {
    defaultValue_ = std::clamp(value, minimum_, maximum_);
}

void ModSlider::setModulatable(bool enabled) {
    modulatable_ = enabled;
    gearButton_->setEnabled(enabled);
    if (!enabled) {
        config_.drawer_open = false;
        drawer_->hide();
        bar_->setShowRange(false);
        bar_->setShowNeedle(false);
    }
    updateBadge();
}

void ModSlider::setConfig(const core::ModConfig& config) {
    updating_ = true;
    // The widget's range was set with setRange() by the panel builder. Older projects saved
    // modulation configs without the parameter range (default 0..1); adopting those bounds
    // here would overwrite the real range and clamp the slider to [0,1].
    core::ModConfig next = config;
    core::normalizeModConfigRange(next, minimum_, maximum_);
    config_ = next;
    minimum_ = config_.min;
    maximum_ = config_.max;
    config_.base = std::clamp(config_.base, minimum_, maximum_);
    config_.modMin = std::clamp(config_.modMin, minimum_, maximum_);
    config_.modMax = std::clamp(config_.modMax, minimum_, maximum_);
    if (config_.modMin > config_.modMax) std::swap(config_.modMin, config_.modMax);
    if (config_.modMin == config_.modMax) {
        config_.modMin = minimum_;
        config_.modMax = maximum_;
    }

    updating_ = false;
    updateModeButton();

    bar_->setRangeLimits(minimum_, maximum_);
    bar_->setRangeHandles(config_.modMin, config_.modMax);
    bar_->setBase(config_.base);
    setDrawerOpen(config_.drawer_open || config_.mode != core::ModMode::Basic);
    rebuildBody();
    setEffective(config_.base);
    if (const QByteArray target = qgetenv("RONA_SLIDER_POPUP"); !target.isEmpty()) {
        const QString want = QString::fromUtf8(target);
        if (want == QStringLiteral("1") || paramName_.compare(want, Qt::CaseInsensitive) == 0) {
            QTimer::singleShot(350, this, [this] {
                rowHovered_ = true;
                updateBadge();
                QTimer::singleShot(120, this, [this] { showModeMenu(gearButton_); });
            });
        }
    }
}

void ModSlider::setOnChange(std::function<void(const core::ModConfig&)> callback) {
    onChange_ = std::move(callback);
}

void ModSlider::setEffective(float value) {
    const float next = std::clamp(value, minimum_, maximum_);
    const bool modulated = modulatable_ && config_.mode != core::ModMode::Basic;
    bar_->setShowRange(modulated);
    bar_->setShowNeedle(modulated);
    if (std::fabs(effective_ - next) < 1e-4f) return;
    effective_ = next;
    bar_->setEffective(effective_);
    if (!editing_) updateValueText();
}

void ModSlider::setBandLevels(const std::array<float, 3>& levels) {
    bandLevels_ = levels;
    if (auto* meter = static_cast<BandMeter*>(bandMeter_)) {
        meter->setLevels(levels);
    }
}

void ModSlider::openTypePopup() {
    showModeMenu(gearButton_);
}

void ModSlider::setBase(float value, bool notify) {
    config_.base = std::clamp(value, minimum_, maximum_);
    bar_->setBase(config_.base);
    if (config_.mode == core::ModMode::Basic) effective_ = config_.base;
    updateValueText();
    if (notify) emitChange();
}

void ModSlider::setRangeHandles(float low, float high) {
    config_.modMin = std::clamp(low, minimum_, maximum_);
    config_.modMax = std::clamp(high, minimum_, maximum_);
    if (config_.modMin > config_.modMax) std::swap(config_.modMin, config_.modMax);
    bar_->setRangeHandles(config_.modMin, config_.modMax);
    emitChange();
}

void ModSlider::setMode(core::ModMode mode) {
    config_.mode = mode;
    config_.drawer_open = (mode != core::ModMode::Basic);
    drawer_->setVisible(modulatable_ && config_.drawer_open);
    updateModeButton();
    setEffective(effective_);
    rebuildBody();
    emitChange();
}

void ModSlider::updateModeButton() {
    const bool modulated = config_.mode != core::ModMode::Basic;
    const QString name = QString::fromLatin1(modeLabel(config_.mode));
    modeButton_->setText(name + QStringLiteral("  \u25be"));
    const QString color = modulated ? token("accent").name() : QStringLiteral("#8E8E93");
    const QString background = modulated ? QStringLiteral("#132320") : QStringLiteral("#101012");
    ui::applyStoredStyle(modeButton_, 
        QStringLiteral("QToolButton{border:1px solid %1;border-radius:3px;"
                       "background:%2;color:%1;font-size:10px;text-align:left;"
                       "padding:0 6px;}"
                       "QToolButton:hover{color:#FFFFFF;}")
            .arg(color, background));
}

void ModSlider::showModeMenu(QWidget* anchor) {
    if (!modulatable_) return;
    if (!anchor) anchor = gearButton_;

    QMenu menu(this);
    ui::applyStoredStyle(&menu, QStringLiteral(
        "QMenu{background:#232326;color:#E8E8EC;border:1px solid #34343A;"
        "padding:4px 0;font-size:11px;}"
        "QMenu::item{padding:5px 24px 5px 8px;background:transparent;}"
        "QMenu::item:selected{background:#2E3338;color:#FFFFFF;}"
        "QMenu::item:disabled{color:#6E6E73;}"
        "QMenu::separator{height:1px;background:#34343A;margin:4px 0;}"
        "QMenu::icon{padding-left:6px;}"));

    // Header row showing the parameter name ("Scale", "Opacity", ...), matching Resolume's
    // slider type popup.
    {
        auto* headerAction = new QWidgetAction(&menu);
        auto* headerLabel =
            new QLabel(paramName_.isEmpty() ? QStringLiteral("Parameter") : paramName_, &menu);
        ui::applyStoredStyle(headerLabel, QStringLiteral(
            "QLabel{color:#9A9AA0;font-size:11px;font-weight:700;"
            "padding:5px 16px 6px 26px;background:#232326;}"));
        headerAction->setDefaultWidget(headerLabel);
        menu.addAction(headerAction);
        menu.addSeparator();
    }

    auto add = [&](const char* label, core::ModMode mode) {
        const bool active = (config_.mode == mode);
        QAction* action = menu.addAction(modeDotIcon(active), QString::fromLatin1(label));
        connect(action, &QAction::triggered, this, [this, mode] { setMode(mode); });
    };

    // Resolume Slider Type popup order:
    // Basic, Timeline, BPM Sync, Dashboard, Clip Position, Clip FFT,
    // CrossFader Phase, External FFT, Composition FFT | Envelope (+ MIDI/OSC/DMX) |
    // Start Settings ▸, Presets ▸
    add("Basic", core::ModMode::Basic);
    add("Timeline", core::ModMode::Timeline);
    add("BPM Sync", core::ModMode::BpmSync);
    add("Dashboard", core::ModMode::Dashboard);
    add("Clip Position", core::ModMode::ClipPosition);
    add("Clip FFT", core::ModMode::ClipFft);
    add("CrossFader Phase", core::ModMode::CrossfaderPhase);
    add("External FFT", core::ModMode::ExternalFft);
    add("Composition FFT", core::ModMode::CompositionFft);

    menu.addSeparator();
    add("Envelope", core::ModMode::Envelope);
    add("MIDI / OSC / DMX", core::ModMode::ExternalControl);

    menu.addSeparator();
    {
        QMenu* startMenu = menu.addMenu(QStringLiteral("Start Settings"));
        ui::applyStoredStyle(startMenu, menu.styleSheet());
        QAction* retriggerAct =
            startMenu->addAction(QStringLiteral("Retrigger on clip start"));
        retriggerAct->setCheckable(true);
        retriggerAct->setChecked(config_.retrigger);
        connect(retriggerAct, &QAction::toggled, this, [this](bool on) {
            config_.retrigger = on;
            rebuildBody();
            emitChange();
        });
        QAction* bipolarAct = startMenu->addAction(QStringLiteral("Bipolar (+/-)"));
        bipolarAct->setCheckable(true);
        bipolarAct->setChecked(config_.polarity == core::ModPolarity::Bipolar);
        connect(bipolarAct, &QAction::toggled, this, [this](bool on) {
            config_.polarity =
                on ? core::ModPolarity::Bipolar : core::ModPolarity::Unipolar;
            polarityButton_->setText(on ? QStringLiteral("+/-") : QStringLiteral("+"));
            emitChange();
        });
        if (config_.mode != core::ModMode::Basic) {
            startMenu->addSeparator();
            QAction* toggleDrawer = startMenu->addAction(
                config_.drawer_open ? QStringLiteral("Hide modulation controls")
                                    : QStringLiteral("Show modulation controls"));
            connect(toggleDrawer, &QAction::triggered, this, [this] {
                setDrawerOpen(!config_.drawer_open, true);
            });
        }
    }
    {
        QMenu* presetsMenu = menu.addMenu(QStringLiteral("Presets"));
        ui::applyStoredStyle(presetsMenu, menu.styleSheet());
        QAction* resetDefault = presetsMenu->addAction(QStringLiteral("Reset to Default"));
        connect(resetDefault, &QAction::triggered, this, [this] {
            config_.mode = core::ModMode::Basic;
            config_.drawer_open = false;
            config_.modMin = minimum_;
            config_.modMax = maximum_;
            config_.depth = 1.0f;
            drawer_->setVisible(false);
            bar_->setRangeHandles(config_.modMin, config_.modMax);
            updateModeButton();
            setBase(defaultValue_, true);
            setEffective(defaultValue_);
            rebuildBody();
        });
        QAction* fullRange = presetsMenu->addAction(QStringLiteral("Full Range (0% – 100%)"));
        connect(fullRange, &QAction::triggered, this, [this] {
            setRangeHandles(minimum_, maximum_);
        });
        QAction* halfRange = presetsMenu->addAction(QStringLiteral("Centered Half Range"));
        connect(halfRange, &QAction::triggered, this, [this] {
            const float mid = 0.5f * (minimum_ + maximum_);
            const float quarter = 0.25f * (maximum_ - minimum_);
            setRangeHandles(mid - quarter, mid + quarter);
        });
    }

    menuOpen_ = true;
    updateBadge();
    // Pop up immediately to the left of the gear when there is room, or to the right of
    // the gear (or aligned above the bottom screen edge) so the Parameter row and the
    // full popup menu remain visible without covering the gear icon.
    const QSize hint = menu.sizeHint();
    const QPoint gearGlobal = anchor->mapToGlobal(QPoint(0, 0));
    QPoint pos = anchor->mapToGlobal(QPoint(anchor->width() + 2, -6));
    if (anchor == gearButton_ && gearGlobal.x() >= hint.width() + 8) {
        pos = anchor->mapToGlobal(QPoint(-hint.width() - 4, -8));
    }
    if (QScreen* screen = anchor->screen()) {
        const QRect avail = screen->availableGeometry();
        if (pos.y() + hint.height() > avail.bottom() - 4)
            pos.setY(std::max(avail.top() + 4, avail.bottom() - hint.height() - 4));
        if (pos.y() < avail.top() + 4)
            pos.setY(avail.top() + 4);
    }
    menu.exec(pos);
    menuOpen_ = false;
    rowHovered_ = underMouse();
    updateBadge();
}

void ModSlider::setDrawerOpen(bool open, bool notify) {
    if (!modulatable_) open = false;
    config_.drawer_open = open;
    drawer_->setVisible(open);
    updateBadge();
    if (notify) emitChange();
}

void ModSlider::updateBadge() {
    if (!gearButton_) return;
    if (!modulatable_) {
        gearButton_->setIcon(QIcon());
        ui::applyStoredStyle(gearButton_, 
            QStringLiteral("QToolButton{border:none;background:transparent;}"));
        return;
    }
    const bool modulated = config_.mode != core::ModMode::Basic;
    const bool showGear = rowHovered_ || menuOpen_ || modulated;
    if (!showGear) {
        gearButton_->setIcon(QIcon());
        ui::applyStoredStyle(gearButton_, 
            QStringLiteral("QToolButton{border:none;background:transparent;}"));
    } else {
        const QColor color = modulated ? token("accent")
                             : (menuOpen_ || gearButton_->underMouse()) ? ui::themedColor("#E8E8EC")
                                                                        : ui::themedColor("#9A9AA2");
        gearButton_->setIcon(gearIcon(color));
        ui::applyStoredStyle(gearButton_, QStringLiteral(
            "QToolButton{border:none;background:transparent;padding:0;}"
            "QToolButton:hover{background:#232328;border-radius:3px;}"));
    }
    gearButton_->setToolTip(
        modulated ? QStringLiteral("Slider type: %1 (click to change)")
                        .arg(QString::fromLatin1(modeLabel(config_.mode)))
                  : QStringLiteral("Slider type (click to choose modulation mode)"));
}

void ModSlider::enterEvent(QEnterEvent* event) {
    rowHovered_ = true;
    updateBadge();
    QWidget::enterEvent(event);
}

void ModSlider::leaveEvent(QEvent* event) {
    if (!menuOpen_) rowHovered_ = false;
    updateBadge();
    QWidget::leaveEvent(event);
}

QString ModSlider::formatValue(float value) const {
    const bool percent = displayScale_ > 1.0f || suffix_ == QStringLiteral("%") ||
                         suffix_ == QStringLiteral("\u00B0");
    return QStringLiteral("%1%2")
        .arg(static_cast<double>(value) * displayScale_, 0, 'f', percent ? 0 : 2)
        .arg(suffix_.isEmpty() ? QString()
                               : (suffix_.startsWith(QLatin1Char(' '))
                                      ? suffix_
                                      : QStringLiteral(" ") + suffix_));
}

void ModSlider::updateValueText() {
    if (editing_) return;
    const QString nextText =
        formatValue(config_.mode == core::ModMode::Basic ? config_.base : effective_);
    if (valueEdit_->text() != nextText) valueEdit_->setText(nextText);
    const QString nextTip =
        config_.mode == core::ModMode::Basic
            ? QStringLiteral("Double-click to type a value")
            : QStringLiteral("Base %1 \u00b7 double-click to edit base")
                  .arg(formatValue(config_.base));
    if (valueEdit_->toolTip() != nextTip) valueEdit_->setToolTip(nextTip);
}

bool ModSlider::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
        rowHovered_ = underMouse() || menuOpen_;
        updateBadge();
    }
    if (event->type() == QEvent::Wheel) {
        QWidget* parent = parentWidget();
        while (parent && !qobject_cast<QScrollArea*>(parent))
            parent = parent->parentWidget();
        if (auto* area = qobject_cast<QScrollArea*>(parent))
            QCoreApplication::sendEvent(area->verticalScrollBar(), event);
        return true;
    }
    if (watched == valueEdit_ && event->type() == QEvent::KeyPress && editing_) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            editing_ = false;
            valueEdit_->setReadOnly(true);
            updateValueText();
            return true;
        }
    }
    if (watched == valueEdit_ && event->type() == QEvent::MouseButtonDblClick) {
        editing_ = true;
        valueEdit_->setReadOnly(false);
        valueEdit_->selectAll();
        const bool whole = displayScale_ > 1.0f || suffix_ == QStringLiteral("%") ||
                           suffix_ == QStringLiteral("\u00B0");
        valueEdit_->setText(QString::number(
            static_cast<double>(config_.base) * displayScale_, 'f',
            whole ? 0 : 2));
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void ModSlider::emitChange() {
    if (onChange_) onChange_(config_);
}

void ModSlider::rebuildBody() {
    bandMeter_ = nullptr;
    clearLayoutTree(body_);

    auto addRow = [this](const QString& label, QWidget* widget) {
        auto* row = new QHBoxLayout();
        row->setSpacing(5);
        auto* text = smallLabel(label, this);
        text->setFixedWidth(56);
        row->addWidget(text);
        row->addWidget(widget, 1);
        body_->addLayout(row);
    };

    auto addPresets = [this](const QString& label,
                             const std::vector<std::pair<QString, float>>& presets,
                             float current, std::function<void(float)> apply) {
        auto* row = new QHBoxLayout();
        row->setSpacing(2);
        auto* text = smallLabel(label, this);
        text->setFixedWidth(56);
        row->addWidget(text);
        for (const auto& preset : presets) {
            const QString& name = preset.first;
            const float value = preset.second;
            auto* button = new QToolButton(this);
            button->setText(name);
            button->setFixedHeight(18);
            button->setMinimumWidth(30);
            const bool active = std::fabs(current - value) < 0.001f;
            ui::applyStoredStyle(button, 
                active ? QStringLiteral("QToolButton{border:1px solid #80FFD2;"
                                        "border-radius:3px;background:#132320;"
                                        "color:#80FFD2;font-size:9px;padding:0 3px;}")
                       : QStringLiteral("QToolButton{border:1px solid #26262A;"
                                        "border-radius:3px;background:#101012;"
                                        "color:#8E8E93;font-size:9px;padding:0 3px;}"
                                        "QToolButton:hover{color:#D8D8DC;}"));
            connect(button, &QToolButton::clicked, this, [this, value, apply] {
                apply(value);
                rebuildBody();
                emitChange();
            });
            row->addWidget(button);
        }
        row->addStretch();
        body_->addLayout(row);
    };

    if (config_.mode == core::ModMode::Basic) {
        auto* note = smallLabel(QStringLiteral("Manual value. Pick a mode to modulate."),
                                this);
        note->setWordWrap(true);
        body_->addWidget(note);
        return;
    }

    auto* depth = new AmountBar(this);
    depth->setValue(config_.depth);
    depth->onChanged = [this](float value) {
        config_.depth = value;
        emitChange();
    };
    addRow(QStringLiteral("Depth"), depth);

    switch (config_.mode) {
    case core::ModMode::Timeline:
    case core::ModMode::ClipPosition:
    case core::ModMode::CrossfaderPhase: {
        auto* start = new QDoubleSpinBox(this);
        start->setRange(0.0, 1.0);
        start->setDecimals(2);
        start->setSingleStep(0.05);
        start->setValue(config_.start);
        connect(start, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.start = static_cast<float>(value);
                    emitChange();
                });
        addRow(QStringLiteral("Start"), start);

        auto* end = new QDoubleSpinBox(this);
        end->setRange(0.0, 1.0);
        end->setDecimals(2);
        end->setSingleStep(0.05);
        end->setValue(config_.end);
        connect(end, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.end = static_cast<float>(value);
                    emitChange();
                });
        addRow(QStringLiteral("End"), end);

        auto* pingPong = new QCheckBox(QStringLiteral("Ping-pong"), this);
        pingPong->setChecked(config_.pingPong);
        connect(pingPong, &QCheckBox::toggled, this, [this](bool on) {
            config_.pingPong = on;
            emitChange();
        });
        addRow(QStringLiteral("Direction"), pingPong);

        if (config_.mode == core::ModMode::Timeline) {
            // Every slider in Timeline mode runs on the composition clock over this window
            // (including media clips, selected/untriggered clips and effect sliders).
            auto* seconds = new QDoubleSpinBox(this);
            seconds->setRange(0.1, 120.0);
            seconds->setDecimals(2);
            seconds->setSingleStep(0.25);
            seconds->setSuffix(QStringLiteral(" s"));
            seconds->setValue(config_.timelineSeconds > 0.05f ? config_.timelineSeconds : 4.0f);
            connect(seconds, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                    [this](double value) {
                        config_.timelineSeconds = static_cast<float>(value);
                        emitChange();
                    });
            addRow(QStringLiteral("Length"), seconds);
        }
        break;
    }
    case core::ModMode::BpmSync: {
        addPresets(QStringLiteral("Cycle"),
                   {{QStringLiteral("1/4"), 0.25f},
                    {QStringLiteral("1/2"), 0.5f},
                    {QStringLiteral("1"), 1.0f},
                    {QStringLiteral("2"), 2.0f},
                    {QStringLiteral("4"), 4.0f}},
                   config_.beats, [this](float value) { config_.beats = value; });

        auto* shape = new QComboBox(this);
        for (const char* name : kShapeLabels) shape->addItem(QString::fromLatin1(name));
        shape->setCurrentIndex(static_cast<int>(config_.shape));
        connect(shape, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.shape = static_cast<core::ModShape>(i);
            emitChange();
        });
        addRow(QStringLiteral("Shape"), shape);

        addPresets(QStringLiteral("Phase"),
                   {{QStringLiteral("0"), 0.0f},
                    {QStringLiteral("1/4"), 0.25f},
                    {QStringLiteral("1/2"), 0.5f},
                    {QStringLiteral("3/4"), 0.75f}},
                   config_.phase, [this](float value) { config_.phase = value; });
        break;
    }
    case core::ModMode::Envelope: {
        auto* shape = new QComboBox(this);
        for (const char* name : kEnvelopeLabels) shape->addItem(QString::fromLatin1(name));
        shape->setCurrentIndex(static_cast<int>(config_.envelope));
        connect(shape, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.envelope = static_cast<core::EnvelopeShape>(i);
            rebuildBody();
            emitChange();
        });
        addRow(QStringLiteral("Shape"), shape);

        addPresets(QStringLiteral("Length"),
                   {{QStringLiteral("0.25s"), 0.25f},
                    {QStringLiteral("0.5s"), 0.5f},
                    {QStringLiteral("1s"), 1.0f},
                    {QStringLiteral("2s"), 2.0f},
                    {QStringLiteral("4s"), 4.0f}},
                   config_.attack + config_.decay + config_.release,
                   [this](float total) {
                       config_.attack = total * 0.2f;
                       config_.decay = total * 0.3f;
                       config_.release = total * 0.5f;
                   });

        auto* curve = new EnvelopeCurve(this);
        curve->setConfig(config_);
        body_->addWidget(curve);

        auto addSeconds = [this, &addRow](const QString& label, float& field) {
            auto* spin = new QDoubleSpinBox(this);
            spin->setRange(0.0, 30.0);
            spin->setDecimals(2);
            spin->setSingleStep(0.01);
            spin->setSuffix(QStringLiteral(" s"));
            spin->setValue(field);
            float* target = &field;
            connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                    [this, target](double value) {
                        *target = static_cast<float>(value);
                        emitChange();
                    });
            addRow(label, spin);
        };

        addSeconds(QStringLiteral("Attack"), config_.attack);
        addSeconds(QStringLiteral("Decay"), config_.decay);

        auto* sustain = new QDoubleSpinBox(this);
        sustain->setRange(0.0, 100.0);
        sustain->setDecimals(0);
        sustain->setSuffix(QStringLiteral("%"));
        sustain->setValue(config_.sustain * 100.0);
        connect(sustain, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.sustain = static_cast<float>(value / 100.0);
                    emitChange();
                });
        addRow(QStringLiteral("Sustain"), sustain);

        addSeconds(QStringLiteral("Release"), config_.release);

        auto* retrigger = new QCheckBox(QStringLiteral("Retrigger on clip start"), this);
        retrigger->setChecked(config_.retrigger);
        connect(retrigger, &QCheckBox::toggled, this, [this](bool on) {
            config_.retrigger = on;
            emitChange();
        });
        addRow(QStringLiteral("Trigger"), retrigger);
        break;
    }
    case core::ModMode::ExternalFft:
    case core::ModMode::CompositionFft:
    case core::ModMode::ClipFft: {
        auto* band = new QComboBox(this);
        band->addItem(QStringLiteral("Low"));
        band->addItem(QStringLiteral("Mid"));
        band->addItem(QStringLiteral("High"));
        band->setCurrentIndex(std::clamp(config_.band, 0, 2));
        connect(band, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.band = i;
            emitChange();
        });
        addRow(QStringLiteral("Band"), band);

        auto* gain = new QDoubleSpinBox(this);
        gain->setRange(0.1, 20.0);
        gain->setDecimals(2);
        gain->setSingleStep(0.1);
        gain->setValue(config_.gain);
        connect(gain, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.gain = static_cast<float>(value);
                    emitChange();
                });
        addRow(QStringLiteral("Gain"), gain);

        auto* smoothing = new QDoubleSpinBox(this);
        smoothing->setRange(0.0, 0.99);
        smoothing->setDecimals(2);
        smoothing->setSingleStep(0.05);
        smoothing->setValue(config_.smoothing);
        connect(smoothing, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.smoothing = static_cast<float>(value);
                    emitChange();
                });
        addRow(QStringLiteral("Smoothing"), smoothing);

        auto* meter = new BandMeter(this);
        meter->setLevels(bandLevels_);
        bandMeter_ = meter;
        body_->addWidget(meter);
        break;
    }
    case core::ModMode::Dashboard: {
        auto* index = new QSpinBox(this);
        index->setRange(1, 8);
        index->setValue(std::clamp(config_.dashboard, 0, 7) + 1);
        connect(index, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
            config_.dashboard = value - 1;
            emitChange();
        });
        addRow(QStringLiteral("Dial"), index);

        auto* note = smallLabel(QStringLiteral("Maps the dashboard dial 0..1 across the "
                                               "slider range."),
                                this);
        note->setWordWrap(true);
        body_->addWidget(note);
        break;
    }
    case core::ModMode::ExternalControl: {
        auto* kind = new QComboBox(this);
        for (const char* name : kExternalLabels) kind->addItem(QString::fromLatin1(name));
        kind->setCurrentIndex(static_cast<int>(config_.external));
        connect(kind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.external = static_cast<core::ExternalKind>(i);
            rebuildBody();
            emitChange();
        });
        addRow(QStringLiteral("Source"), kind);

        if (config_.external == core::ExternalKind::Midi) {
            auto* channel = new QSpinBox(this);
            channel->setRange(1, 16);
            channel->setValue(std::clamp(config_.midiChannel, 0, 15) + 1);
            connect(channel, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
                config_.midiChannel = v - 1;
                emitChange();
            });
            addRow(QStringLiteral("Channel"), channel);

            auto* cc = new QSpinBox(this);
            cc->setRange(0, 127);
            cc->setValue(std::clamp(config_.midiCc, 0, 127));
            connect(cc, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
                config_.midiCc = v;
                emitChange();
            });
            addRow(QStringLiteral("CC"), cc);

            auto* learnBtn = new QToolButton(this);
            learnBtn->setText(QStringLiteral("MIDI Learn (Move Knob)"));
            learnBtn->setCheckable(true);
            learnBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            ui::applyStoredStyle(learnBtn, QStringLiteral(
                "QToolButton{background:#181B20;border:1px solid #2F3540;border-radius:3px;"
                "color:#C8D0DC;padding:3px 6px;font-size:10px;}"
                "QToolButton:checked{background:#1D3831;border-color:#80FFD2;color:#80FFD2;font-weight:700;}"));
            auto* learnTimer = new QTimer(learnBtn);
            learnTimer->setInterval(40);
            auto startEp = std::make_shared<uint64_t>(0);
            connect(learnBtn, &QToolButton::toggled, this, [learnBtn, learnTimer, startEp](bool on) {
                if (on) {
                    *startEp = ExternalControlHub::instance().lastMidiCcEpoch();
                    learnBtn->setText(QStringLiteral("Listening for MIDI CC…"));
                    learnTimer->start();
                } else {
                    learnTimer->stop();
                    learnBtn->setText(QStringLiteral("MIDI Learn (Move Knob)"));
                }
            });
            connect(learnTimer, &QTimer::timeout, this,
                    [this, channel, cc, learnBtn, learnTimer, startEp] {
                        if (ExternalControlHub::instance().lastMidiCcEpoch() == *startEp) return;
                        int learnedCh = 0, learnedCc = 0, learnedVal = 0;
                        if (ExternalControlHub::instance().lastMidiCc(learnedCh, learnedCc, learnedVal)) {
                            learnTimer->stop();
                            const QSignalBlocker b1(channel);
                            const QSignalBlocker b2(cc);
                            const QSignalBlocker b3(learnBtn);
                            channel->setValue(learnedCh + 1);
                            cc->setValue(learnedCc);
                            learnBtn->setChecked(false);
                            learnBtn->setText(QStringLiteral("Learned Ch %1 · CC %2")
                                                  .arg(learnedCh + 1)
                                                  .arg(learnedCc));
                            config_.midiChannel = learnedCh;
                            config_.midiCc = learnedCc;
                            emitChange();
                        }
                    });
            addRow(QStringLiteral("Learn"), learnBtn);
        } else if (config_.external == core::ExternalKind::Osc) {
            auto* address = new QLineEdit(QString::fromStdString(config_.oscAddress), this);
            address->setToolTip(QStringLiteral("UDP OSC Port 7001 (e.g. /rona/slider; Resolume memakai 7000)"));
            connect(address, &QLineEdit::editingFinished, this, [this, address] {
                config_.oscAddress = address->text().toStdString();
                emitChange();
            });
            addRow(QStringLiteral("Address"), address);

            auto* oscLearnBtn = new QToolButton(this);
            oscLearnBtn->setText(QStringLiteral("OSC Learn (Port 7001)"));
            oscLearnBtn->setCheckable(true);
            oscLearnBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            ui::applyStoredStyle(oscLearnBtn, QStringLiteral(
                "QToolButton{background:#181B20;border:1px solid #2F3540;border-radius:3px;"
                "color:#C8D0DC;padding:3px 6px;font-size:10px;}"
                "QToolButton:checked{background:#1D3831;border-color:#80FFD2;color:#80FFD2;font-weight:700;}"));
            auto* oscTimer = new QTimer(oscLearnBtn);
            oscTimer->setInterval(50);
            auto oscEp = std::make_shared<uint64_t>(0);
            connect(oscLearnBtn, &QToolButton::toggled, this,
                    [oscLearnBtn, oscTimer, oscEp](bool on) {
                        if (on) {
                            *oscEp = ExternalControlHub::instance().lastOscEpoch();
                            oscLearnBtn->setText(QStringLiteral("Listening UDP 7001…"));
                            oscTimer->start();
                        } else {
                            oscTimer->stop();
                            oscLearnBtn->setText(QStringLiteral("OSC Learn (Port 7001)"));
                        }
                    });
            connect(oscTimer, &QTimer::timeout, this,
                    [this, address, oscLearnBtn, oscTimer, oscEp] {
                        if (ExternalControlHub::instance().lastOscEpoch() == *oscEp) return;
                        const std::string addr = ExternalControlHub::instance().lastOscAddress();
                        if (!addr.empty()) {
                            oscTimer->stop();
                            const QSignalBlocker bl(oscLearnBtn);
                            oscLearnBtn->setChecked(false);
                            oscLearnBtn->setText(QStringLiteral("Learned %1")
                                                     .arg(QString::fromStdString(addr)));
                            address->setText(QString::fromStdString(addr));
                            config_.oscAddress = addr;
                            emitChange();
                        }
                    });
            addRow(QStringLiteral("Learn"), oscLearnBtn);
        } else {
            auto* dmx = new QSpinBox(this);
            dmx->setRange(1, 512);
            dmx->setToolTip(QStringLiteral("Art-Net UDP Port 6454 · Universe 0 · Channel 1..512"));
            dmx->setValue(std::clamp(config_.dmxChannel, 1, 512));
            connect(dmx, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
                config_.dmxChannel = v;
                emitChange();
            });
            addRow(QStringLiteral("Channel"), dmx);
        }
        break;
    }
    default:
        break;
    }

    installWheelGuards();
}

} // namespace rona::ui
