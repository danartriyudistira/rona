#include "ui/mod_slider.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace rona::ui {
namespace {

const char* kModeLabels[] = {"Basic",       "Timeline",      "BPM Sync",
                             "Envelope",    "External FFT",  "Composition FFT",
                             "Clip FFT",    "Dashboard",     "MIDI / OSC / DMX"};

const char* kShapeLabels[] = {"Sine", "Saw", "Triangle", "Square", "Random"};
const char* kEnvelopeLabels[] = {"AR", "ADSR"};
const char* kExternalLabels[] = {"MIDI CC", "OSC", "DMX"};

QLabel* smallLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    return label;
}

} // namespace

ModSlider::ModSlider(QWidget* parent) : QWidget(parent) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(3);

    auto* top = new QHBoxLayout();
    top->setSpacing(6);
    label_ = smallLabel(QStringLiteral("Value"), this);
    label_->setFixedWidth(76);
    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setRange(0, 1000);
    valueLabel_ = new QLabel(this);
    valueLabel_->setFixedWidth(48);
    valueLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueLabel_->setStyleSheet(QStringLiteral("color:#D8D8DC;font-size:10px;"));
    top->addWidget(label_);
    top->addWidget(slider_, 1);
    top->addWidget(valueLabel_);
    outer->addLayout(top);

    auto* modeRow = new QHBoxLayout();
    modeRow->setSpacing(6);
    auto* modeLabel = smallLabel(QStringLiteral("Mode"), this);
    modeLabel->setFixedWidth(76);
    modeBox_ = new QComboBox(this);
    for (const char* name : kModeLabels) modeBox_->addItem(QString::fromLatin1(name));
    badge_ = new QLabel(this);
    badge_->setStyleSheet(QStringLiteral(
        "color:#4FE6DA;border:1px solid #4FE6DA55;border-radius:3px;"
        "font-size:9px;letter-spacing:1px;padding:0 4px;"));
    badge_->hide();
    effectiveLabel_ = new QLabel(this);
    effectiveLabel_->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    modeRow->addWidget(modeLabel);
    modeRow->addWidget(modeBox_, 1);
    modeRow->addWidget(badge_);
    modeRow->addWidget(effectiveLabel_);
    outer->addLayout(modeRow);

    settings_ = new QVBoxLayout();
    settings_->setContentsMargins(76, 0, 0, 0);
    settings_->setSpacing(3);
    outer->addLayout(settings_);

    connect(slider_, &QSlider::valueChanged, this, [this](int value) {
        if (updating_) return;
        applyBaseFromSlider(value);
    });
    connect(modeBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (updating_) return;
                setMode(static_cast<core::ModMode>(index));
            });

    setConfig(config_);
}

void ModSlider::setLabel(const QString& text) { label_->setText(text); }

void ModSlider::setDisplay(float multiplier, const QString& suffix) {
    displayScale_ = multiplier <= 0.0f ? 1.0f : multiplier;
    suffix_ = suffix;
    updateValueLabels();
}

void ModSlider::setRange(float minimum, float maximum) {
    minimum_ = minimum;
    maximum_ = maximum;
    if (config_.min == 0.0f && config_.max == 1.0f) {
        config_.min = minimum;
        config_.max = maximum;
    }
    updateValueLabels();
}

void ModSlider::setConfig(const core::ModConfig& config) {
    updating_ = true;
    config_ = config;
    if (minimum_ != maximum_ && config_.min == config_.max) {
        config_.min = minimum_;
        config_.max = maximum_;
    }
    minimum_ = config_.min;
    maximum_ = config_.max;

    const QSignalBlocker blockSlider(slider_);
    const QSignalBlocker blockMode(modeBox_);
    const float span = maximum_ - minimum_;
    const float normalized = span != 0.0f ? (config_.base - minimum_) / span : 0.0f;
    slider_->setValue(static_cast<int>(std::lround(normalized * 1000.0f)));
    modeBox_->setCurrentIndex(static_cast<int>(config_.mode));
    updating_ = false;

    rebuildSettings();
    updateValueLabels();
    setEffective(config_.base);
}

void ModSlider::setOnChange(std::function<void(const core::ModConfig&)> callback) {
    onChange_ = std::move(callback);
}

void ModSlider::setEffective(float value) {
    effective_ = value;
    const bool modulated = config_.mode != core::ModMode::Basic;
    badge_->setVisible(modulated);
    badge_->setText(QString::fromLatin1(kModeLabels[static_cast<int>(config_.mode)]).toUpper());
    effectiveLabel_->setText(modulated ? QStringLiteral("eff %1%2")
                                            .arg(static_cast<double>(value) * displayScale_, 0, 'f',
                                                 displayScale_ > 1.0f ? 0 : 2)
                                            .arg(suffix_)
                                      : QString());
}

void ModSlider::applyBaseFromSlider(int sliderValue) {
    const float span = maximum_ - minimum_;
    config_.base = minimum_ + span * static_cast<float>(sliderValue) / 1000.0f;
    updateValueLabels();
    if (config_.mode == core::ModMode::Basic) setEffective(config_.base);
    emitChange();
}

void ModSlider::updateValueLabels() {
    const double shown = static_cast<double>(config_.base) * displayScale_;
    valueLabel_->setText(QStringLiteral("%1%2")
                             .arg(shown, 0, 'f', displayScale_ > 1.0f ? 0 : 2)
                             .arg(suffix_));
}

void ModSlider::setMode(core::ModMode mode) {
    const bool fromBasic = config_.mode == core::ModMode::Basic;
    config_.mode = mode;
    if (fromBasic && mode != core::ModMode::BpmSync) {
        // Timeline/Envelope/FFT/Dashboard/External look natural starting at the base.
        config_.polarity = core::ModPolarity::Unipolar;
    }
    rebuildSettings();
    setEffective(effective_);
    emitChange();
}

void ModSlider::emitChange() {
    if (onChange_) onChange_(config_);
}

void ModSlider::rebuildSettings() {
    while (QLayoutItem* item = settings_->takeAt(0)) {
        if (QWidget* widget = item->widget()) widget->deleteLater();
        delete item;
    }

    auto addRow = [this](const QString& label, QWidget* widget) {
        auto* row = new QHBoxLayout();
        row->setSpacing(6);
        auto* text = smallLabel(label, this);
        text->setFixedWidth(54);
        row->addWidget(text);
        row->addWidget(widget, 1);
        settings_->addLayout(row);
    };

    if (config_.mode == core::ModMode::Basic) return;

    auto* depth = new QDoubleSpinBox(this);
    depth->setRange(0.0, 100.0);
    depth->setDecimals(0);
    depth->setSuffix(QStringLiteral("%"));
    depth->setValue(config_.depth * 100.0);
    connect(depth, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double value) {
                config_.depth = static_cast<float>(value / 100.0);
                emitChange();
            });
    addRow(QStringLiteral("Depth"), depth);

    auto* polarity = new QComboBox(this);
    polarity->addItem(QStringLiteral("Bipolar"));
    polarity->addItem(QStringLiteral("Unipolar"));
    polarity->setCurrentIndex(config_.polarity == core::ModPolarity::Unipolar ? 1 : 0);
    connect(polarity, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        config_.polarity = i == 1 ? core::ModPolarity::Unipolar : core::ModPolarity::Bipolar;
        emitChange();
    });
    addRow(QStringLiteral("Polarity"), polarity);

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
        addRow(QStringLiteral("Shape"), pingPong);
        break;
    }
    case core::ModMode::BpmSync: {
        auto* beats = new QDoubleSpinBox(this);
        beats->setRange(0.0625, 32.0);
        beats->setDecimals(3);
        beats->setSingleStep(0.25);
        beats->setSuffix(QStringLiteral(" beats"));
        beats->setValue(config_.beats);
        connect(beats, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    config_.beats = static_cast<float>(value);
                    emitChange();
                });
        addRow(QStringLiteral("Cycle"), beats);

        auto* shape = new QComboBox(this);
        for (const char* name : kShapeLabels) shape->addItem(QString::fromLatin1(name));
        shape->setCurrentIndex(static_cast<int>(config_.shape));
        connect(shape, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.shape = static_cast<core::ModShape>(i);
            emitChange();
        });
        addRow(QStringLiteral("Shape"), shape);
        break;
    }
    case core::ModMode::Envelope: {
        auto* shape = new QComboBox(this);
        for (const char* name : kEnvelopeLabels) shape->addItem(QString::fromLatin1(name));
        shape->setCurrentIndex(static_cast<int>(config_.envelope));
        connect(shape, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.envelope = static_cast<core::EnvelopeShape>(i);
            emitChange();
        });
        addRow(QStringLiteral("Shape"), shape);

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
        addRow(QStringLiteral("Smooth"), smoothing);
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
        break;
    }
    case core::ModMode::ExternalControl: {
        auto* kind = new QComboBox(this);
        for (const char* name : kExternalLabels) kind->addItem(QString::fromLatin1(name));
        kind->setCurrentIndex(static_cast<int>(config_.external));
        connect(kind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            config_.external = static_cast<core::ExternalKind>(i);
            rebuildSettings();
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
}

} // namespace rona::ui
