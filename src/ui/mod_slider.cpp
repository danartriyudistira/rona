#include "ui/mod_slider.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace rona::ui {
namespace {

const char* kModeLabels[] = {"Basic",       "Timeline",     "BPM Sync",
                             "Envelope",    "External FFT", "Composition FFT",
                             "Clip FFT",    "Dashboard",    "MIDI / OSC / DMX"};

const char* kShapeLabels[] = {"Sine", "Saw", "Triangle", "Square", "Random"};
const char* kEnvelopeLabels[] = {"AR", "ADSR"};
const char* kExternalLabels[] = {"MIDI CC", "OSC", "DMX"};

QLabel* smallLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    return label;
}

} // namespace

/// The compact slider bar: dark track, fill up to base, draggable range handles and a
/// real-time needle for the effective value.
class ParamSliderBar : public QWidget {
public:
    explicit ParamSliderBar(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(22);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    std::function<void(float)> onBaseChanged;
    std::function<void(float, float)> onRangeChanged;
    std::function<void()> onReset;

    void setRangeLimits(float minimum, float maximum) {
        minimum_ = minimum;
        maximum_ = maximum;
        update();
    }
    void setBase(float value) {
        base_ = value;
        update();
    }
    void setEffective(float value) {
        effective_ = value;
        update();
    }
    void setRangeHandles(float low, float high) {
        handleLow_ = std::clamp(low, minimum_, maximum_);
        handleHigh_ = std::clamp(high, minimum_, maximum_);
        if (handleLow_ > handleHigh_) std::swap(handleLow_, handleHigh_);
        update();
    }
    void setShowRange(bool show) {
        showRange_ = show;
        update();
    }
    void setShowNeedle(bool show) {
        showNeedle_ = show;
        update();
    }
    void setLabel(const QString& label) {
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
        painter.setBrush(QColor("#141414"));
        painter.drawRoundedRect(track, 4.0, 4.0);

        if (trigger_) {
            // A held trigger reads as pressed: the whole body lights up.
            if (base_ > minimum_ + 0.001f) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(128, 255, 210, 180));
                painter.drawRoundedRect(track.adjusted(1.0, 1.0, -1.0, -1.0), 3.0, 3.0);
            }
            painter.setPen(base_ > minimum_ + 0.001f ? QColor("#0B1210") : QColor("#8E8E93"));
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
        painter.setBrush(QColor("#2C2C2C"));
        painter.drawRoundedRect(fill, 3.0, 3.0);
        const double baseX = track.left() + track.width() * baseRatio;
        painter.setPen(QPen(QColor("#80FFD2"), 3.0));
        painter.drawLine(QPointF(baseX, track.top() + 2.0),
                         QPointF(baseX, track.bottom() - 2.0));

        if (!label_.isEmpty()) {
            QFont font = painter.font();
            font.setPixelSize(10);
            font.setBold(false);
            painter.setFont(font);
            painter.setPen(QColor("#8E8E93"));
            painter.drawText(track.adjusted(8.0, 0.0, -8.0, 0.0),
                             Qt::AlignLeft | Qt::AlignVCenter, label_);
        }

        if (showRange_) {
            const double lowX = track.left() + track.width() * (handleLow_ - minimum_) / span;
            const double highX =
                track.left() + track.width() * (handleHigh_ - minimum_) / span;
            painter.setPen(QPen(QColor("#8E8E93"), 1.0));
            painter.drawLine(QPointF(lowX, track.top() + 2.0),
                             QPointF(lowX, track.bottom() - 2.0));
            painter.drawLine(QPointF(highX, track.top() + 2.0),
                             QPointF(highX, track.bottom() - 2.0));
            painter.setBrush(QColor("#8E8E93"));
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
            painter.setBrush(QColor("#80FFD2"));
            painter.drawRect(live);
            painter.setPen(QPen(QColor("#FFFFFF"), 1.0));
            painter.drawLine(QPointF(x, track.top() + 2.0),
                             QPointF(x, track.bottom() - 2.0));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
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

        if (showRange_ && std::fabs(x - lowX) < 7.0 && handleLow_ < handleHigh_) {
            drag_ = DragLow;
        } else if (showRange_ && std::fabs(x - highX) < 7.0 &&
                   handleLow_ < handleHigh_) {
            drag_ = DragHigh;
        } else {
            drag_ = DragBase;
            applyBase(x);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (drag_ == DragNone) return;
        if (trigger_) return; // a trigger does not scrub
        const double x = event->position().x();
        if (drag_ == DragBase) {
            applyBase(x);
            return;
        }
        const double span = std::max(0.0001, static_cast<double>(maximum_ - minimum_));
        const double ratio = std::clamp(x / std::max(1.0, static_cast<double>(width())),
                                        0.0, 1.0);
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
        painter.setPen(QPen(QColor("#26262A"), 1.0));
        painter.setBrush(QColor("#0C0C0E"));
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
        painter.setPen(QPen(QColor("#80FFD2"), 1.5));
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
            painter.setPen(QPen(QColor("#26262A"), 1.0));
            painter.setBrush(QColor("#101012"));
            painter.drawRoundedRect(bar, 2.0, 2.0);
            const double level = std::clamp(static_cast<double>(levels_[i]), 0.0, 1.0);
            QRectF fill = bar.adjusted(1, 1, -1, -1);
            fill.setWidth(fill.width() * level);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#80FFD2"));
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
        painter.setPen(QPen(QColor("#26262A"), 1.0));
        painter.setBrush(QColor("#101012"));
        painter.drawRoundedRect(track.adjusted(0.5, 0.5, -0.5, -0.5), 3.0, 3.0);

        const double center = track.center().x();
        const double x = center + track.width() * 0.5 * value_;
        QRectF fill(std::min(center, x), 1.0, std::fabs(x - center),
                    track.height() - 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(79, 230, 218, 120));
        painter.drawRect(fill);
        painter.setPen(QPen(QColor("#8E8E93"), 1.0));
        painter.drawLine(QPointF(center, 1.0), QPointF(center, track.height() - 1.0));

        painter.setPen(QColor("#D8D8DC"));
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
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(2);

    auto* row = new QHBoxLayout();
    row->setSpacing(5);

    expandButton_ = new QToolButton(this);
    expandButton_->setFixedSize(18, 22);
    expandButton_->setText(QStringLiteral(">"));
    expandButton_->setToolTip(QStringLiteral("Show modulation"));
    expandButton_->setStyleSheet(QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#6E6E73;font-size:12px;}"
        "QToolButton:hover{color:#80FFD2;}"));
    row->addWidget(expandButton_);

    auto makeNudge = [this, row](const QString& text, float direction, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setFixedSize(15, 22);
        button->setText(text);
        button->setToolTip(tip);
        button->setStyleSheet(QStringLiteral(
            "QToolButton{border:none;background:transparent;color:#6E6E73;"
            "font-size:11px;padding:0;}"
            "QToolButton:hover{background:#1E1E1E;color:#C8C8C8;border-radius:2px;}"));
        connect(button, &QToolButton::clicked, this, [this, direction] {
            setBase(config_.base + direction * step_, true);
        });
        row->addWidget(button);
        return button;
    };
    minusButton_ = makeNudge(QStringLiteral("-"), -1.0f, QStringLiteral("Decrease"));
    plusButton_ = makeNudge(QStringLiteral("+"), 1.0f, QStringLiteral("Increase"));

    bar_ = new ParamSliderBar(this);
    row->addWidget(bar_, 1);

    valueEdit_ = new QLineEdit(this);
    valueEdit_->setReadOnly(true);
    valueEdit_->setFixedWidth(60);
    valueEdit_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueEdit_->setStyleSheet(QStringLiteral(
        "QLineEdit{border:none;background:transparent;color:#8E8E93;font-size:10px;"
        "padding:0 2px;}"
        "QLineEdit:hover{background:#1A1A1A;color:#C8C8C8;border-radius:2px;}"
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

    resetButton_ = new QToolButton(this);
    resetButton_->setFixedSize(18, 22);
    resetButton_->setText(QStringLiteral("R"));
    resetButton_->setToolTip(QStringLiteral("Reset to default"));
    resetButton_->setStyleSheet(QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#6E6E73;font-size:12px;}"
        "QToolButton:hover{color:#80FFD2;}"));
    row->addWidget(resetButton_);

    outer->addLayout(row);

    drawer_ = new QWidget(this);
    auto* drawerLayout = new QVBoxLayout(drawer_);
    drawerLayout->setContentsMargins(24, 4, 0, 6);
    drawerLayout->setSpacing(4);

    auto* header = new QHBoxLayout();
    header->setSpacing(5);
    modeButton_ = new QToolButton(drawer_);
    modeButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    modeButton_->setMinimumHeight(22);
    modeButton_->setCursor(Qt::PointingHandCursor);
    modeButton_->setText(QStringLiteral("Basic  v"));
    header->addWidget(modeButton_, 1);
    polarityButton_ = new QToolButton(drawer_);
    polarityButton_->setFixedSize(24, 22);
    polarityButton_->setText(QStringLiteral("+/-"));
    polarityButton_->setToolTip(QStringLiteral("Bipolar / unipolar"));
    polarityButton_->setStyleSheet(QStringLiteral(
        "QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#D8D8DC;font-size:11px;}QToolButton:hover{color:#80FFD2;}"));
    header->addWidget(polarityButton_);
    drawerLayout->addLayout(header);

    body_ = new QVBoxLayout();
    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(3);
    drawerLayout->addLayout(body_);
    outer->addWidget(drawer_);

    connect(expandButton_, &QToolButton::clicked, this,
            [this] { setDrawerOpen(!config_.drawer_open, true); });
    connect(resetButton_, &QToolButton::clicked, this, [this] {
        setBase(defaultValue_, true);
    });
    connect(modeButton_, &QToolButton::clicked, this, [this] { showModeMenu(); });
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
    valueEdit_->setVisible(false);
    resetButton_->setVisible(false);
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

void ModSlider::setLabel(const QString& text) { bar_->setLabel(text); }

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
    expandButton_->setVisible(enabled);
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
    config_ = config;
    if (config_.min == config_.max) {
        config_.min = minimum_;
        config_.max = maximum_;
    }
    if (config_.modMin == config_.modMax) {
        config_.modMin = config_.min;
        config_.modMax = config_.max;
    }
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
    setDrawerOpen(config_.drawer_open);
    rebuildBody();
    setEffective(config_.base);
}

void ModSlider::setOnChange(std::function<void(const core::ModConfig&)> callback) {
    onChange_ = std::move(callback);
}

void ModSlider::setEffective(float value) {
    effective_ = std::clamp(value, minimum_, maximum_);
    const bool modulated = modulatable_ && config_.mode != core::ModMode::Basic;
    bar_->setShowRange(modulated);
    bar_->setShowNeedle(modulated);
    bar_->setEffective(effective_);
    updateBadge();
    if (!editing_) updateValueText();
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
    updateModeButton();
    setEffective(effective_);
    rebuildBody();
    emitChange();
}

void ModSlider::updateModeButton() {
    const bool modulated = config_.mode != core::ModMode::Basic;
    const QString name = QString::fromLatin1(kModeLabels[static_cast<int>(config_.mode)]);
    modeButton_->setText(name + QStringLiteral("  v"));
    const QString color = modulated ? QStringLiteral("#80FFD2") : QStringLiteral("#8E8E93");
    const QString background = modulated ? QStringLiteral("#132320") : QStringLiteral("#101012");
    modeButton_->setStyleSheet(
        QStringLiteral("QToolButton{border:1px solid %1;border-radius:3px;"
                       "background:%2;color:%1;font-size:10px;text-align:left;"
                       "padding:0 6px;}"
                       "QToolButton:hover{color:#8EF6EC;}")
            .arg(color, background));
}

void ModSlider::showModeMenu() {
    if (!modulatable_) return;
    QMenu menu(this);
    auto add = [&](const char* label, core::ModMode mode) {
        QAction* action = menu.addAction(QString::fromLatin1(label));
        action->setCheckable(true);
        action->setChecked(config_.mode == mode);
        connect(action, &QAction::triggered, this, [this, mode] { setMode(mode); });
    };

    add("Basic", core::ModMode::Basic);
    menu.addSection(QStringLiteral("Time"));
    add("Timeline", core::ModMode::Timeline);
    add("BPM Sync", core::ModMode::BpmSync);
    add("Envelope", core::ModMode::Envelope);
    menu.addSection(QStringLiteral("FFT"));
    add("External FFT", core::ModMode::ExternalFft);
    add("Composition FFT", core::ModMode::CompositionFft);
    add("Clip FFT", core::ModMode::ClipFft);
    menu.addSection(QStringLiteral("Global"));
    add("Dashboard", core::ModMode::Dashboard);
    menu.addSection(QStringLiteral("External"));
    add("MIDI / OSC / DMX", core::ModMode::ExternalControl);

    menu.exec(modeButton_->mapToGlobal(QPoint(0, modeButton_->height())));
}

void ModSlider::setDrawerOpen(bool open, bool notify) {
    if (!modulatable_) open = false;
    config_.drawer_open = open;
    drawer_->setVisible(open);
    expandButton_->setText(open ? QStringLiteral("v") : QStringLiteral(">"));
    updateBadge();
    if (notify) emitChange();
}

void ModSlider::updateBadge() {
    const bool modulated = config_.mode != core::ModMode::Basic;
    expandButton_->setStyleSheet(
        modulated ? QStringLiteral("QToolButton{border:none;background:transparent;"
                                   "color:#80FFD2;font-size:12px;}"
                                   "QToolButton:hover{color:#8EF6EC;}")
                  : QStringLiteral("QToolButton{border:none;background:transparent;"
                                   "color:#6E6E73;font-size:12px;}"
                                   "QToolButton:hover{color:#80FFD2;}"));
    expandButton_->setToolTip(
        modulated ? QStringLiteral("Modulated (%1)").arg(
                        QString::fromLatin1(kModeLabels[static_cast<int>(config_.mode)]))
                  : QStringLiteral("Show modulation"));
}

QString ModSlider::formatValue(float value) const {
    const bool percent = displayScale_ > 1.0f;
    return QStringLiteral("%1%2")
        .arg(static_cast<double>(value) * displayScale_, 0, 'f', percent ? 0 : 2)
        .arg(suffix_);
}

void ModSlider::updateValueText() {
    if (editing_) return;
    valueEdit_->setText(formatValue(config_.mode == core::ModMode::Basic
                                       ? config_.base
                                       : effective_));
    valueEdit_->setToolTip(
        config_.mode == core::ModMode::Basic
            ? QStringLiteral("Double-click to type a value")
            : QStringLiteral("Base %1 · double-click to edit base")
                  .arg(formatValue(config_.base)));
}

bool ModSlider::eventFilter(QObject* watched, QEvent* event) {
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
        valueEdit_->setText(QString::number(
            static_cast<double>(config_.base) * displayScale_, 'f',
            displayScale_ > 1.0f ? 0 : 2));
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void ModSlider::emitChange() {
    if (onChange_) onChange_(config_);
}

void ModSlider::rebuildBody() {
    while (QLayoutItem* item = body_->takeAt(0)) {
        if (QWidget* widget = item->widget()) widget->deleteLater();
        delete item;
    }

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
        for (const auto& [name, value] : presets) {
            auto* button = new QToolButton(this);
            button->setText(name);
            button->setFixedHeight(18);
            button->setMinimumWidth(30);
            const bool active = std::fabs(current - value) < 0.001f;
            button->setStyleSheet(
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
    case core::ModMode::Timeline: {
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

        // Clips without a media duration (HTML, image, text, generator) run Timeline over a
        // fixed window; this is where that window is set. Media clips ignore it and follow
        // their own playhead.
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
        } else if (config_.external == core::ExternalKind::Osc) {
            auto* address = new QLineEdit(QString::fromStdString(config_.oscAddress), this);
            connect(address, &QLineEdit::editingFinished, this, [this, address] {
                config_.oscAddress = address->text().toStdString();
                emitChange();
            });
            addRow(QStringLiteral("Address"), address);
        } else {
            auto* dmx = new QSpinBox(this);
            dmx->setRange(1, 512);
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
