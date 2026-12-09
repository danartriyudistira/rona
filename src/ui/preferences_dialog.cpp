#include "ui/preferences_dialog.h"

#include <vector>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "platform/preferences.h"
#include "render/audio_engine.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::ui {
namespace {

struct AudioDevice {
    QString name;
    QString id;
};

QString currentMonitoringId() {
#if defined(RONA_HAVE_OBS)
    const char* name = nullptr;
    const char* id = nullptr;
    obs_get_audio_monitoring_device(&name, &id);
    return id ? QString::fromUtf8(id) : QString();
#else
    return {};
#endif
}

bool monitoringAvailable() {
#if defined(RONA_HAVE_OBS)
    return obs_audio_monitoring_available();
#else
    return false;
#endif
}

} // namespace

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Preferences"));
    resize(600, 360);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Preferences"), this);
    title->setStyleSheet(
        QStringLiteral("color:#E8FFF8;font-size:16px;font-weight:600;"));
    root->addWidget(title);

    auto* tabs = new QTabWidget(this);
    auto* audioPage = new QWidget(tabs);
    auto* audioLayout = new QVBoxLayout(audioPage);
    audioLayout->setContentsMargins(10, 10, 10, 10);
    audioLayout->setSpacing(8);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    monitorDevice_ = new QComboBox(audioPage);
    monitorDevice_->setMinimumWidth(340);
    form->addRow(QStringLiteral("Monitor / output device"), monitorDevice_);
    audioLayout->addLayout(form);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(6);
    auto* refresh = new QPushButton(QStringLiteral("Refresh"), audioPage);
    auto* test = new QPushButton(QStringLiteral("Test tone"), audioPage);
    buttons->addWidget(refresh);
    buttons->addWidget(test);
    buttons->addStretch();
    audioLayout->addLayout(buttons);

    monitoringState_ = new QLabel(audioPage);
    monitoringState_->setWordWrap(true);
    monitoringState_->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    audioLayout->addWidget(monitoringState_);

    auto* note = new QLabel(
        QStringLiteral("This selects the device OBS monitoring plays through, which is "
                       "what you hear from Rona. Audio inputs will be added as a separate "
                       "device choice when the audio-input source lands."),
        audioPage);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#6E6E73;font-size:10px;"));
    audioLayout->addWidget(note);
    audioLayout->addStretch();

    status_ = new QLabel(audioPage);
    status_->setWordWrap(true);
    status_->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:10px;"));
    audioLayout->addWidget(status_);

    tabs->addTab(audioPage, QStringLiteral("Audio"));
    root->addWidget(tabs, 1);

    auto* dialogButtons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
    connect(dialogButtons, &QDialogButtonBox::accepted, this, [this] {
        if (apply()) accept();
    });
    connect(dialogButtons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (QPushButton* applyButton = dialogButtons->button(QDialogButtonBox::Apply))
        connect(applyButton, &QPushButton::clicked, this, [this] { apply(); });
    root->addWidget(dialogButtons);

    connect(refresh, &QPushButton::clicked, this, [this] { refreshDevices(); });
    connect(test, &QPushButton::clicked, this,
            [] { render::AudioEngine::instance().playTestTone(); });

    refreshDevices();

    const bool available = monitoringAvailable();
    monitoringState_->setText(
        available ? QStringLiteral("Audio monitoring is available.")
                  : QStringLiteral("Audio monitoring is not available on this machine. "
                                   "Check the Windows output device."));
    test->setEnabled(available && monitorDevice_->count() > 0);
    connect(monitorDevice_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, test](int) {
                test->setEnabled(monitoringAvailable() && monitorDevice_->currentData().isValid());
            });

    // Test hook: apply the first device without clicking, then inspect preferences.json.
    if (qEnvironmentVariableIsSet("RONA_PREF_APPLY")) {
        QTimer::singleShot(1200, this, [this] { apply(); });
    }
}

void PreferencesDialog::refreshDevices() {
    const QString current = currentMonitoringId();
    const QString saved = QString::fromStdString(Preferences::instance().audio.monitorDeviceId);
    QString preferred = current.isEmpty() ? saved : current;

    monitorDevice_->clear();
    std::vector<AudioDevice> devices;
#if defined(RONA_HAVE_OBS)
    obs_enum_audio_monitoring_devices(
        [](void* data, const char* name, const char* id) -> bool {
            if (name && id) {
                auto* list = static_cast<std::vector<AudioDevice>*>(data);
                list->push_back(AudioDevice{QString::fromUtf8(name), QString::fromUtf8(id)});
            }
            return true;
        },
        &devices);
#endif

    int selected = -1;
    for (const AudioDevice& device : devices) {
        monitorDevice_->addItem(device.name, device.id);
        if (!preferred.isEmpty() && device.id == preferred)
            selected = monitorDevice_->count() - 1;
    }

    if (devices.empty()) {
        monitorDevice_->addItem(QStringLiteral("No output device found"), QString());
        monitorDevice_->setEnabled(false);
    } else {
        monitorDevice_->setEnabled(true);
        monitorDevice_->setCurrentIndex(selected >= 0 ? selected : 0);
        if (selected < 0 && !saved.isEmpty() && preferred == saved) {
            status_->setText(
                QStringLiteral("Saved device is not connected; choose an available device."));
        }
    }
}

bool PreferencesDialog::apply() {
    const QString id = monitorDevice_->currentData().toString();
    const QString name = monitorDevice_->currentText();
    if (id.isEmpty()) {
        status_->setText(QStringLiteral("No output device selected."));
        return false;
    }

    if (!render::AudioEngine::instance().setMonitoringDevice(name.toStdString(),
                                                              id.toStdString())) {
        status_->setText(QStringLiteral("OBS could not switch to that device."));
        return false;
    }

    Preferences& preferences = Preferences::instance();
    preferences.audio.monitorDeviceId = id.toStdString();
    preferences.audio.monitorDeviceName = name.toStdString();
    if (!preferences.save()) {
        status_->setText(QStringLiteral("Device applied, but preferences could not be saved."));
        return false;
    }

    status_->setText(QStringLiteral("Output device: %1").arg(name));
    return true;
}

} // namespace rona::ui
