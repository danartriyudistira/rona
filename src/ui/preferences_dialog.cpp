#include "ui/preferences_dialog.h"

#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <QComboBox>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "core/platform_sources.h"
#include "platform/paths.h"
#include "platform/asio_backend.h"
#include "platform/plugin_manager.h"
#include "platform/preferences.h"
#include "platform/spout_sender.h"
#include "ui/feature_flags.h"
#include "ui/theme.h"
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

/// OBS's WASAPI input source exposes its capture devices as a property list. Creating a
/// private probe source is the same enumeration OBS itself uses, so it cannot drift from
/// the device ids the source accepts.
std::vector<AudioDevice> inputDevices() {
    std::vector<AudioDevice> devices;
#if defined(RONA_HAVE_OBS)
    obs_source_t* probe =
        obs_source_create_private(platform_sources::kAudioInput, "Rona Input Devices", nullptr);
    if (!probe) return devices;
    obs_properties_t* properties = obs_source_properties(probe);
    obs_property_t* device = properties ? obs_properties_get(properties, "device_id") : nullptr;
    if (device && obs_property_get_type(device) == OBS_PROPERTY_LIST) {
        const size_t count = obs_property_list_item_count(device);
        for (size_t i = 0; i < count; ++i) {
            const char* name = obs_property_list_item_name(device, i);
            const char* value = obs_property_list_item_string(device, i);
            if (std::getenv("RONA_PREF_DEBUG"))
                std::fprintf(stderr, "rona-input device[%zu] name=%s value=%s\n", i,
                             name ? name : "(null)", value ? value : "(null)");
            if (name && value)
                devices.push_back(AudioDevice{QString::fromUtf8(name), QString::fromUtf8(value)});
        }
    }
    if (properties) obs_properties_destroy(properties);
    obs_source_release(probe);
#endif
    return devices;
}

} // namespace

PreferencesDialog::PreferencesDialog(QWidget* parent,
                                     std::function<void(const QString&)> onThemeChanged)
    : QDialog(parent), onThemeChanged_(std::move(onThemeChanged)) {
    setWindowTitle(QStringLiteral("Preferences"));
    resize(600, 380);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Preferences"), this);
    title->setStyleSheet(
        QStringLiteral("color:#E8FFF8;font-size:16px;font-weight:600;"));
    root->addWidget(title);

    tabs_ = new QTabWidget(this);
    auto* audioPage = new QWidget(tabs_);
    auto* audioLayout = new QVBoxLayout(audioPage);
    audioLayout->setContentsMargins(10, 10, 10, 10);
    audioLayout->setSpacing(8);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    monitorDevice_ = new QComboBox(audioPage);
    monitorDevice_->setMinimumWidth(340);
    backendBox_ = new QComboBox(audioPage);
    backendBox_->addItem(QStringLiteral("OBS / WASAPI (compatible)"), QStringLiteral("obs"));
    backendBox_->addItem(QStringLiteral("ASIO (low latency / external soundcard)"),
                         QStringLiteral("asio"));
    form->insertRow(0, QStringLiteral("Audio backend"), backendBox_);

    form->addRow(QStringLiteral("Monitor / output device"), monitorDevice_);

    asioDevice_ = new QComboBox(audioPage);
    asioDevice_->setMinimumWidth(340);
    form->addRow(QStringLiteral("ASIO device"), asioDevice_);

    asioSampleRate_ = new QComboBox(audioPage);
    asioSampleRate_->addItem(QStringLiteral("44.1 kHz"), 44100);
    asioSampleRate_->addItem(QStringLiteral("48 kHz"), 48000);
    asioSampleRate_->addItem(QStringLiteral("96 kHz"), 96000);
    form->addRow(QStringLiteral("Sample rate"), asioSampleRate_);
    asioBufferFrames_ = new QComboBox(audioPage);
    for (const int frames : {64, 128, 256, 512, 1024})
        asioBufferFrames_->addItem(QString::number(frames) + QStringLiteral(" samples"), frames);
    form->addRow(QStringLiteral("Buffer size"), asioBufferFrames_);

    auto* asioInputLabel = new QLabel(QStringLiteral("Input Configuration"), audioPage);
    asioInputLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#E8FFF8;"));
    audioLayout->addWidget(asioInputLabel);
    asioInputList_ = new QListWidget(audioPage);
    asioInputList_->setMaximumHeight(90);
    audioLayout->addWidget(asioInputList_);

    auto* asioOutputLabel = new QLabel(QStringLiteral("Output Configuration"), audioPage);
    asioOutputLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#E8FFF8;"));
    audioLayout->addWidget(asioOutputLabel);
    asioOutputList_ = new QListWidget(audioPage);
    asioOutputList_->setMaximumHeight(120);
    audioLayout->addWidget(asioOutputList_);

    inputDevice_ = new QComboBox(audioPage);
    inputDevice_->setMinimumWidth(340);
    form->addRow(QStringLiteral("Audio input device"), inputDevice_);
    audioLayout->addLayout(form);

    monitorInputs_ = new QCheckBox(
        QStringLiteral("Monitor audio inputs (speakers/mic feedback risk)"), audioPage);
    monitorInputs_->setToolTip(
        QStringLiteral("Off by default. When enabled, audio-input sources play through the "
                       "selected output device."));
    audioLayout->addWidget(monitorInputs_);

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

    tabs_->addTab(audioPage, QStringLiteral("Audio"));

    // --- Appearance / Theme ------------------------------------------------
    appearancePage_ = new QWidget(tabs_);
    auto* appearanceLayout = new QVBoxLayout(appearancePage_);
    appearanceLayout->setContentsMargins(10, 10, 10, 10);
    appearanceLayout->setSpacing(10);

    auto* appearanceForm = new QFormLayout();
    appearanceForm->setLabelAlignment(Qt::AlignLeft);
    appearanceForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    themeBox_ = new QComboBox(appearancePage_);
    themeBox_->setMinimumWidth(340);
    const QString activeTheme = currentThemeId();
    int themeSelected = 0;
    const auto& themes = availableThemes();
    for (size_t i = 0; i < themes.size(); ++i) {
        QPixmap swatch(14, 14);
        swatch.fill(Qt::transparent);
        {
            QPainter p(&swatch);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor("#2E2E34"), 1.0));
            p.setBrush(QColor(QLatin1String(themes[i].accentHex)));
            p.drawRoundedRect(QRectF(1.0, 1.0, 12.0, 12.0), 3.0, 3.0);
        }
        const QString id = QString::fromLatin1(themes[i].id);
        const QString label = (i == 0)
                                  ? QStringLiteral("%1 (Default)")
                                        .arg(QString::fromLatin1(themes[i].name))
                                  : QString::fromLatin1(themes[i].name);
        themeBox_->addItem(QIcon(swatch), label, id);
        if (id.compare(activeTheme, Qt::CaseInsensitive) == 0)
            themeSelected = static_cast<int>(i);
    }
    themeBox_->setCurrentIndex(themeSelected);
    appearanceForm->addRow(QStringLiteral("Application theme"), themeBox_);
    appearanceLayout->addLayout(appearanceForm);

    auto* themeNote = new QLabel(
        QStringLiteral("Rona Monochrome is the default theme (pure monochrome grayscale). "
                       "You can also switch to Resolume Arena or other workstation themes; "
                       "panels, faders, clip cells and controls update immediately and your "
                       "choice is saved in preferences.json."),
        appearancePage_);
    themeNote->setWordWrap(true);
    themeNote->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    appearanceLayout->addWidget(themeNote);
    appearanceLayout->addStretch();

    connect(themeBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (index < 0 || !themeBox_) return;
                const QString chosenId = themeBox_->itemData(index).toString();
                if (chosenId.isEmpty()) return;
                Preferences::instance().theme = chosenId.toStdString();
                Preferences::instance().save();
                if (onThemeChanged_) {
                    onThemeChanged_(chosenId);
                } else {
                    setTheme(chosenId);
                }
            });

    tabs_->addTab(appearancePage_, QStringLiteral("Appearance"));

    // --- Video output / Spout (Windows) or Syphon (macOS) -------------------
    videoPage_ = new QWidget(tabs_);
    auto* videoLayout = new QVBoxLayout(videoPage_);
    videoLayout->setContentsMargins(10, 10, 10, 10);
    videoLayout->setSpacing(8);

    auto* videoForm = new QFormLayout();
    videoForm->setLabelAlignment(Qt::AlignLeft);
    videoForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

#if defined(__APPLE__)
    const QString shareLabel = QStringLiteral("Syphon");
    const QString shareToggle = QStringLiteral("Enable Syphon output (share the final composition)");
    const QString shareNoteText =
        QStringLiteral("Syphon shares the composed program frame with OBS, Resolume, TouchDesigner, "
                       "VDMX, MadMapper or any Syphon client on this Mac. It runs beside the normal "
                       "preview and OutputWindow, so audio monitoring keeps working. Frames are "
                       "published from the Metal composition texture at the current composition size.");
#else
    const QString shareLabel = QStringLiteral("Spout2");
    const QString shareToggle = QStringLiteral("Enable Spout output (share the final composition)");
    const QString shareNoteText =
        QStringLiteral("Spout shares the composed program frame with OBS, Resolume, TouchDesigner "
                       "or any Spout receiver on this PC. It runs beside the normal preview and "
                       "OutputWindow, so OBS/WASAPI monitoring keeps working. When Rona is built "
                       "without the external Spout2 SDK this page still saves the preference but "
                       "the sender stays off.");
#endif
    spoutEnabled_ = new QCheckBox(shareToggle, videoPage_);
    spoutName_ = new QLineEdit(videoPage_);
    spoutName_->setMinimumWidth(260);
    spoutName_->setMaxLength(255);
    spoutName_->setPlaceholderText(QStringLiteral("Rona Output"));
    videoForm->addRow(shareLabel, spoutEnabled_);
    videoForm->addRow(QStringLiteral("Sender name"), spoutName_);
    videoLayout->addLayout(videoForm);

    spoutStatus_ = new QLabel(videoPage_);
    spoutStatus_->setWordWrap(true);
    spoutStatus_->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:11px;"));
    videoLayout->addWidget(spoutStatus_);

    auto* spoutNote = new QLabel(shareNoteText, videoPage_);
    spoutNote->setWordWrap(true);
    spoutNote->setStyleSheet(QStringLiteral("color:#6E6E73;font-size:10px;"));
    videoLayout->addWidget(spoutNote);
    videoLayout->addStretch();

    tabs_->addTab(videoPage_, QStringLiteral("Video"));

    connect(spoutEnabled_, &QCheckBox::toggled, this, [this](bool on) {
        if (spoutName_) spoutName_->setEnabled(on);
    });

    auto* spoutTimer = new QTimer(this);
    connect(spoutTimer, &QTimer::timeout, this, [this] { refreshSpoutStatus(); });
    spoutTimer->start(500);

    // --- Plugins -----------------------------------------------------------
    if (kCablesEnabled) {
        pluginsPage_ = new QWidget(tabs_);
        auto* pluginsLayout = new QVBoxLayout(pluginsPage_);
        pluginsLayout->setContentsMargins(10, 10, 10, 10);
        pluginsLayout->setSpacing(8);

        pluginTitle_ = new QLabel(QStringLiteral("Cables Standalone"), pluginsPage_);
        pluginTitle_->setStyleSheet(
            QStringLiteral("color:#E8FFF8;font-size:14px;font-weight:600;"));
        pluginsLayout->addWidget(pluginTitle_);

        pluginState_ = new QLabel(pluginsPage_);
        pluginState_->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:11px;"));
        pluginsLayout->addWidget(pluginState_);

        pluginDetail_ = new QLabel(pluginsPage_);
        pluginDetail_->setWordWrap(true);
        pluginDetail_->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
        pluginsLayout->addWidget(pluginDetail_);

        pluginProgress_ = new QProgressBar(pluginsPage_);
        pluginProgress_->setRange(0, 100);
        pluginProgress_->setTextVisible(true);
        pluginProgress_->hide();
        pluginsLayout->addWidget(pluginProgress_);

        auto* pluginButtons = new QHBoxLayout();
        pluginButtons->setSpacing(6);
        pluginEnable_ = new QPushButton(pluginsPage_);
        pluginDisable_ = new QPushButton(QStringLiteral("Disable"), pluginsPage_);
        pluginCancel_ = new QPushButton(QStringLiteral("Cancel"), pluginsPage_);
        pluginReveal_ = new QPushButton(QStringLiteral("Reveal folder"), pluginsPage_);
        pluginRemove_ = new QPushButton(QStringLiteral("Remove"), pluginsPage_);
        pluginButtons->addWidget(pluginEnable_);
        pluginButtons->addWidget(pluginDisable_);
        pluginButtons->addWidget(pluginCancel_);
        pluginButtons->addWidget(pluginReveal_);
        pluginButtons->addWidget(pluginRemove_);
        pluginButtons->addStretch();
        pluginsLayout->addLayout(pluginButtons);

        pluginError_ = new QLabel(pluginsPage_);
        pluginError_->setWordWrap(true);
        pluginError_->setStyleSheet(QStringLiteral("color:#FF9F0A;font-size:10px;"));
        pluginsLayout->addWidget(pluginError_);

        auto* pluginNote = new QLabel(
            QStringLiteral("Cables diunduh dari rilis GitHub resmi cables.gl saat diaktifkan, "
                           "lalu diekstrak otomatis ke folder plugins Rona. Tidak perlu extract "
                           "atau installer manual. Windows SmartScreen bisa muncul saat pertama "
                           "menjalankan cables.exe karena file belum ditandatangani."),
            pluginsPage_);
        pluginNote->setWordWrap(true);
        pluginNote->setStyleSheet(QStringLiteral("color:#6E6E73;font-size:10px;"));
        pluginsLayout->addWidget(pluginNote);
        pluginsLayout->addStretch();

        connect(pluginEnable_, &QPushButton::clicked, this, [this] { setCablesEnabled(true); });
        connect(pluginDisable_, &QPushButton::clicked, this, [this] { setCablesEnabled(false); });
        connect(pluginCancel_, &QPushButton::clicked, this,
                [] { PluginManager::instance().cancelDownload(); });
        connect(pluginReveal_, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(PluginManager::instance().rootDir()));
        });
        connect(pluginRemove_, &QPushButton::clicked, this, [this] {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("Remove plugin"),
                QStringLiteral("Hapus plugin Cables dari folder Rona?"));
            if (answer != QMessageBox::Yes) return;
            PluginManager::instance().setEnabled(QStringLiteral("cables"), false);
            QDir(PluginManager::instance().pluginDir(QStringLiteral("cables")))
                .removeRecursively();
            PluginManager::instance().setEnabled(QStringLiteral("cables"), false);
        });

        tabs_->addTab(pluginsPage_, QStringLiteral("Plugins"));
        connect(&PluginManager::instance(), &PluginManager::pluginsChanged, this,
                [this] { refreshPluginPage(); });
    }
    root->addWidget(tabs_, 1);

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
    refreshPluginPage();
    if (spoutEnabled_) {
        const auto& videoPrefs = Preferences::instance().video;
        spoutEnabled_->setChecked(videoPrefs.spoutEnabled);
        spoutName_->setText(QString::fromStdString(videoPrefs.spoutSenderName));
        spoutName_->setEnabled(videoPrefs.spoutEnabled);
        if (!platform::SpoutSender::supported()) {
#if defined(__APPLE__)
            spoutEnabled_->setToolTip(
                QStringLiteral("Rona was built without the Syphon framework."));
#else
            spoutEnabled_->setToolTip(
                QStringLiteral("Rona was built without the external Spout2 SDK."));
#endif
        }
        refreshSpoutStatus();
    }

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
    connect(backendBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                const bool asio = backendBox_ && backendBox_->currentData().toString() == "asio";
                if (monitorDevice_) monitorDevice_->setEnabled(!asio);
                if (asioDevice_) asioDevice_->setEnabled(asio && asioDevice_->count() > 0);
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
    asioDevice_->clear();
    const std::string savedBackend = Preferences::instance().audio.backend;
    const int backendIndex = backendBox_->findData(QString::fromStdString(savedBackend));
    backendBox_->setCurrentIndex(backendIndex >= 0 ? backendIndex : 0);

    const std::string savedAsio = Preferences::instance().audio.asioDeviceName;
    const auto asioDevices = platform::AsioBackend::devices();
    int asioSelected = -1;
    for (const auto& device : asioDevices) {
        asioDevice_->addItem(QString::fromStdString(device.name),
                             QString::fromStdString(device.name));
        if (device.name == savedAsio) asioSelected = asioDevice_->count() - 1;
    }
    if (asioDevices.empty()) {
        asioDevice_->addItem(QStringLiteral("No ASIO driver found"), QString());
        asioDevice_->setEnabled(false);
    } else {
        asioDevice_->setCurrentIndex(asioSelected >= 0 ? asioSelected : 0);
        asioDevice_->setEnabled(savedBackend == "asio");
    }

    asioInputList_->clear();
    asioOutputList_->clear();
    const int savedRate = Preferences::instance().audio.asioSampleRate;
    const int savedFrames = Preferences::instance().audio.asioBufferFrames;
    const int rateIndex = asioSampleRate_->findData(savedRate);
    asioSampleRate_->setCurrentIndex(rateIndex >= 0 ? rateIndex : 1);
    const int framesIndex = asioBufferFrames_->findData(savedFrames);
    asioBufferFrames_->setCurrentIndex(framesIndex >= 0 ? framesIndex : 3);
    const auto asioInputs = render::AudioEngine::instance().asioInputChannels();
    const auto asioOutputs = render::AudioEngine::instance().asioOutputChannels();
    const auto& savedInputs = Preferences::instance().audio.asioInputChannels;
    const auto& savedOutputs = Preferences::instance().audio.asioOutputChannels;
    auto channelSelected = [](const std::vector<int>& values, int index) {
        return values.empty() || std::find(values.begin(), values.end(), index) != values.end();
    };
    for (const auto& channel : asioInputs) {
        auto* item = new QListWidgetItem(
            QStringLiteral("Input %1 — %2").arg(channel.index + 1)
                .arg(QString::fromStdString(channel.name)), asioInputList_);
        item->setData(Qt::UserRole, channel.index);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(channelSelected(savedInputs, channel.index) ? Qt::Checked : Qt::Unchecked);
    }
    for (const auto& channel : asioOutputs) {
        auto* item = new QListWidgetItem(
            QStringLiteral("Output %1 — %2").arg(channel.index + 1)
                .arg(QString::fromStdString(channel.name)), asioOutputList_);
        item->setData(Qt::UserRole, channel.index);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(channelSelected(savedOutputs, channel.index) ? Qt::Checked : Qt::Unchecked);
    }
    if (asioOutputs.empty()) {
        asioOutputList_->addItem(QStringLiteral("Open ASIO backend and restart to inspect channels"));
    } else {
    }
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

    // Input devices are only needed by audio-input clips. The synthetic first item means
    // "let Windows/OBS use the default endpoint".
    const QString savedInput = QString::fromStdString(Preferences::instance().audio.inputDeviceId);
    inputDevice_->clear();
    inputDevice_->addItem(QStringLiteral("System default"), QString());
    const std::vector<AudioDevice> inputs = inputDevices();
    int inputSelected = 0;
    for (const AudioDevice& device : inputs) {
        inputDevice_->addItem(device.name, device.id);
        if (!savedInput.isEmpty() && device.id == savedInput)
            inputSelected = inputDevice_->count() - 1;
    }
    inputDevice_->setCurrentIndex(inputSelected);
    inputDevice_->setEnabled(true);
    monitorInputs_->setChecked(Preferences::instance().audio.monitorInputs);
    const bool asio = backendBox_->currentData().toString() == "asio";
    backendBox_->setEnabled(true);
    monitorDevice_->setEnabled(!asio && !devices.empty());
    asioSampleRate_->setEnabled(asio);
    asioBufferFrames_->setEnabled(asio);
    asioInputList_->setEnabled(asio && !asioInputs.empty());
    asioOutputList_->setEnabled(asio && !asioOutputs.empty());
}

void PreferencesDialog::refreshSpoutStatus() {
    if (!spoutStatus_) return;
    const platform::SpoutSender::Status s = platform::SpoutSender::instance().status();
#if defined(__APPLE__)
    const QString share = QStringLiteral("Syphon");
    const QString shareUnavailable =
        QStringLiteral("Syphon: unavailable — this build has no Syphon framework linked.");
#else
    const QString share = QStringLiteral("Spout");
    const QString shareUnavailable =
        QStringLiteral("Spout: unavailable — this build has no Spout2 SDK configured.");
#endif
    if (!s.supported) {
        spoutStatus_->setText(shareUnavailable);
        return;
    }
    if (!s.enabled) {
        spoutStatus_->setText(share + QStringLiteral(": off."));
        return;
    }
    if (!s.active) {
        spoutStatus_->setText(share + QStringLiteral(": enabled — sender opens on the next "
                                                     "composition frame."));
        return;
    }
    QString text = share + QStringLiteral(": active — %1×%2 as \"%3\" (%4 frames).")
                               .arg(s.width)
                               .arg(s.height)
                               .arg(QString::fromStdString(s.name))
                               .arg(s.frames);
    if (!s.error.empty())
        text += QStringLiteral(" Last note: %1").arg(QString::fromStdString(s.error));
    spoutStatus_->setText(text);
}

bool PreferencesDialog::apply() {
    Preferences& preferences = Preferences::instance();
    if (spoutEnabled_) {
        preferences.video.spoutEnabled = spoutEnabled_->isChecked();
        const QString name = spoutName_->text().trimmed();
        preferences.video.spoutSenderName =
            name.isEmpty() ? std::string("Rona Output") : name.toStdString();
        platform::SpoutSender::instance().configure(preferences.video.spoutEnabled,
                                                    preferences.video.spoutSenderName);
        preferences.save();
        refreshSpoutStatus();
    }
    if (themeBox_ && themeBox_->currentData().isValid()) {
        const QString chosenTheme = themeBox_->currentData().toString();
        if (!chosenTheme.isEmpty()) {
            preferences.theme = chosenTheme.toStdString();
            if (onThemeChanged_)
                onThemeChanged_(chosenTheme);
            else
                setTheme(chosenTheme);
        }
    }

    const QString backend = backendBox_->currentData().toString();
    if (backend == QStringLiteral("asio")) {
        const QString asioName = asioDevice_->currentData().toString();
        if (asioName.isEmpty()) {
            status_->setText(QStringLiteral("No ASIO device selected; using OBS/WASAPI."));
            return false;
        }
        preferences.audio.backend = "asio";
        preferences.audio.asioDeviceName = asioName.toStdString();
        // Keep the negotiated/user-selected device settings. Do not silently force 48 kHz
        // when ASIO4ALL or the hardware is configured for 44.1 kHz.
        preferences.audio.asioSampleRate = asioSampleRate_->currentData().toInt();
        preferences.audio.asioBufferFrames = asioBufferFrames_->currentData().toInt();
        preferences.audio.asioInputChannels.clear();
        for (int i = 0; i < asioInputList_->count(); ++i)
            if (asioInputList_->item(i)->checkState() == Qt::Checked)
                preferences.audio.asioInputChannels.push_back(
                    asioInputList_->item(i)->data(Qt::UserRole).toInt());
        preferences.audio.asioOutputChannels.clear();
        for (int i = 0; i < asioOutputList_->count(); ++i)
            if (asioOutputList_->item(i)->checkState() == Qt::Checked)
                preferences.audio.asioOutputChannels.push_back(
                    asioOutputList_->item(i)->data(Qt::UserRole).toInt());
        if (asioOutputList_->count() > 0 && preferences.audio.asioOutputChannels.empty())
            preferences.audio.asioOutputChannels.push_back(-1); // explicit: no outputs enabled
        if (asioInputList_->count() > 0 && preferences.audio.asioInputChannels.empty())
            preferences.audio.asioInputChannels.push_back(-1); // explicit: no inputs enabled
        preferences.audio.inputDeviceId = inputDevice_->currentData().toString().toStdString();
        preferences.audio.inputDeviceName = inputDevice_->currentText().toStdString();
        preferences.audio.monitorInputs = monitorInputs_->isChecked();
        if (!preferences.save()) {
            status_->setText(QStringLiteral("ASIO selected, but preferences could not be saved."));
            return false;
        }
        if (render::AudioEngine::instance().switchBackend("asio"))
            status_->setText(QStringLiteral("ASIO active — switched live."));
        else
            status_->setText(QStringLiteral("ASIO saved. Restart Rona to activate the backend."));
        return true;
    }

    preferences.audio.backend = "obs";
    const QString id = monitorDevice_->currentData().toString();
    const QString name = monitorDevice_->currentText();
    if (id.isEmpty()) {
        preferences.audio.inputDeviceId = inputDevice_->currentData().toString().toStdString();
        preferences.audio.inputDeviceName = inputDevice_->currentText().toStdString();
        preferences.audio.monitorInputs = monitorInputs_->isChecked();
        if (!preferences.save()) {
            status_->setText(QStringLiteral("WASAPI selected, but preferences could not be saved."));
            return false;
        }
        if (render::AudioEngine::instance().switchBackend("obs"))
            status_->setText(QStringLiteral("WASAPI/OBS active — switched live."));
        else
            status_->setText(QStringLiteral("WASAPI/OBS saved. Restart Rona to activate the backend."));
        return true;
    }

    if (!render::AudioEngine::instance().setMonitoringDevice(name.toStdString(),
                                                               id.toStdString())) {
        // Switching away from ASIO is a restart-time operation. Do not reject the backend
        // selection just because OBS cannot take the device while ASIO owns it.
        preferences.audio.monitorDeviceId = id.toStdString();
        preferences.audio.monitorDeviceName = name.toStdString();
        preferences.audio.inputDeviceId = inputDevice_->currentData().toString().toStdString();
        preferences.audio.inputDeviceName = inputDevice_->currentText().toStdString();
        preferences.audio.monitorInputs = monitorInputs_->isChecked();
        if (!preferences.save()) {
            status_->setText(QStringLiteral("WASAPI selected, but preferences could not be saved."));
            return false;
        }
        if (render::AudioEngine::instance().switchBackend("obs"))
            status_->setText(QStringLiteral("WASAPI/OBS active — switched live."));
        else
            status_->setText(QStringLiteral("WASAPI/OBS saved. Restart Rona to activate the backend."));
        return true;
    }

    preferences.audio.monitorDeviceId = id.toStdString();
    preferences.audio.monitorDeviceName = name.toStdString();
    preferences.audio.inputDeviceId = inputDevice_->currentData().toString().toStdString();
    preferences.audio.inputDeviceName = inputDevice_->currentText().toStdString();
    preferences.audio.monitorInputs = monitorInputs_->isChecked();
    if (!preferences.save()) {
        status_->setText(QStringLiteral("Device applied, but preferences could not be saved."));
        return false;
    }

    if (render::AudioEngine::instance().switchBackend("obs"))
        status_->setText(QStringLiteral("WASAPI/OBS active — switched live: %1").arg(name));
    else
        status_->setText(QStringLiteral("Output device saved: %1").arg(name));
    return true;
}

void PreferencesDialog::showPluginsTab() {
    if (tabs_ && pluginsPage_) tabs_->setCurrentWidget(pluginsPage_);
}

void PreferencesDialog::showAppearanceTab() {
    if (tabs_ && appearancePage_) tabs_->setCurrentWidget(appearancePage_);
}

void PreferencesDialog::refreshPluginPage() {
    if (!pluginsPage_) return;
    PluginManager& manager = PluginManager::instance();
    const PluginCatalogEntry* entry = manager.find(QStringLiteral("cables"));
    if (!entry) return;

    const bool installed = manager.isInstalled(entry->id);
    const bool enabled = manager.isEnabled(entry->id);
    const bool downloading = manager.downloadInProgress();

    if (enabled) {
        pluginState_->setText(
            QStringLiteral("Enabled — %1 %2").arg(entry->name, entry->version));
        pluginState_->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:11px;"));
    } else if (installed) {
        pluginState_->setText(
            QStringLiteral("Installed — disabled (%1 %2)").arg(entry->name, entry->version));
        pluginState_->setStyleSheet(QStringLiteral("color:#FFD166;font-size:11px;"));
    } else {
        pluginState_->setText(QStringLiteral("Not installed — download ~315 MB"));
        pluginState_->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:11px;"));
    }

    const QString path = manager.executablePath(entry->id);
    pluginDetail_->setText(
        QStringLiteral("Publisher: %1\nLicense: %2 (%3)\nExecutable: %4")
            .arg(entry->publisher, entry->license, entry->pageUrl,
                 path.isEmpty() ? QStringLiteral("plugins/cables/") : path));

    pluginEnable_->setVisible(!enabled);
    pluginEnable_->setEnabled(!downloading);
    pluginEnable_->setText(installed ? QStringLiteral("Enable")
                                     : QStringLiteral("Download && Enable"));
    pluginDisable_->setVisible(enabled);
    pluginDisable_->setEnabled(!downloading);
    pluginRemove_->setVisible(installed);
    pluginRemove_->setEnabled(!downloading && !enabled);
    pluginReveal_->setVisible(installed);
    pluginCancel_->setVisible(downloading);
    pluginProgress_->setVisible(downloading);
}

void PreferencesDialog::setCablesEnabled(bool enabled) {
    PluginManager& manager = PluginManager::instance();
    const QString id = QStringLiteral("cables");
    pluginError_->clear();

    if (!enabled) {
        manager.setEnabled(id, false);
        refreshPluginPage();
        return;
    }
    if (manager.isEnabled(id)) return;
    if (manager.isInstalled(id)) {
        manager.setEnabled(id, true);
        refreshPluginPage();
        return;
    }

    QString error;
    if (manager.installFromBundled(id, &error) && manager.isInstalled(id)) {
        manager.setEnabled(id, true);
        refreshPluginPage();
        return;
    }
    downloadCables();
}

void PreferencesDialog::downloadCables() {
    PluginManager& manager = PluginManager::instance();
    const PluginCatalogEntry* entry = manager.find(QStringLiteral("cables"));
    if (!entry || manager.downloadInProgress()) return;

    pluginError_->clear();
    pluginProgress_->setRange(0, 100);
    pluginProgress_->setValue(0);
    pluginProgress_->show();
    pluginEnable_->setEnabled(false);
    pluginDisable_->setEnabled(false);
    pluginRemove_->setEnabled(false);
    pluginCancel_->setVisible(true);

    QPointer<PreferencesDialog> self(this);
    const QString id = entry->id;
    manager.downloadAndInstall(
        id,
        [self](qint64 received, qint64 total) {
            if (!self) return;
            if (total <= 0) total = 330592912;
            const int percent =
                static_cast<int>(std::clamp<double>(100.0 * received / total, 0.0, 100.0));
            self->pluginProgress_->setValue(percent);
            self->pluginState_->setText(
                QStringLiteral("Downloading Cables… %1 / %2 MB")
                    .arg(received / 1048576.0, 0, 'f', 1)
                    .arg(total / 1048576.0, 0, 'f', 1));
        },
        [self, id](bool ok, const QString& error) {
            if (!self) return;
            self->pluginProgress_->hide();
            self->pluginCancel_->setVisible(false);
            if (!ok) {
                self->pluginError_->setText(error);
                self->refreshPluginPage();
                return;
            }
            PluginManager::instance().setEnabled(id, true);
            self->refreshPluginPage();
        });
}

} // namespace rona::ui
