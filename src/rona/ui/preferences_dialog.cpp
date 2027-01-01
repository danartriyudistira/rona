#include "rona/ui/preferences_dialog.h"
#include "nodes/core/node_graph.h"

#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <QStringList>

#include <QComboBox>
#include <QCoreApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "rona/domain/platform_sources.h"
#include "rona/platform/paths.h"
#include "rona/platform/addon_manager.h"
#include "rona/platform/asio_backend.h"
#include "rona/platform/preferences.h"
#include "rona/platform/spout_sender.h"
#if defined(RONA_HAVE_DISPLAY)
#include "stage_mapping/source.h"
#endif
#include "rona/ui/theme.h"
#include "rona/ui/theme_editor_dialog.h"
#include "rona/engine/audio_engine.h"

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

QString audioBackendName() {
#if defined(__APPLE__)
    return QStringLiteral("CoreAudio/OBS");
#else
    return QStringLiteral("WASAPI/OBS");
#endif
}

QString formatAddonSize(qint64 bytes) {
    if (bytes <= 0) return QStringLiteral("ukuran tidak diketahui");
    if (bytes >= 1024 * 1024)
        return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 0);
}

QString addonActionStyle() {
    return QStringLiteral(
        "QPushButton{background:#23403C;color:#E8FFF8;border:1px solid #345A54;"
        "border-radius:4px;padding:6px 12px;font-size:12px;font-weight:600;}"
        "QPushButton:hover{background:#2C504A;}"
        "QPushButton:pressed{background:#1B322F;}"
        "QPushButton:disabled{background:#1E2022;color:#6E7276;border-color:#2A2C2E;}");
}

QString addonSecondaryStyle() {
    return QStringLiteral(
        "QPushButton{background:#232426;color:#C9CCCF;border:1px solid #34363A;"
        "border-radius:4px;padding:6px 12px;font-size:12px;font-weight:600;}"
        "QPushButton:hover{background:#2C2E31;color:#FFFFFF;}"
        "QPushButton:pressed{background:#1B1C1E;}");
}

} // namespace

PreferencesDialog::PreferencesDialog(QWidget* parent,
                                     std::function<void(const QString&)> onThemeChanged,
                                     std::function<void(int, int)> onCanvasChanged,
                                     int canvasWidth, int canvasHeight,
                                     platform::AddonManager* addonManager)
    : QDialog(parent),
      onThemeChanged_(std::move(onThemeChanged)),
      onCanvasChanged_(std::move(onCanvasChanged)),
      addonManager_(addonManager) {
    setWindowTitle(QStringLiteral("Preferences"));
    resize(760, 600);
    setMinimumSize(640, 480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Preferences"), this);
    ui::applyStoredStyle(title, 
        QStringLiteral("color:#E8FFF8;font-size:16px;font-weight:600;"));
    root->addWidget(title);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("preferencesTabs"));
    tabs_->tabBar()->setExpanding(false);
    tabs_->tabBar()->setElideMode(Qt::ElideNone);
    tabs_->tabBar()->setUsesScrollButtons(false);
    tabs_->setStyleSheet(QStringLiteral(
        "QTabWidget::pane{border:1px solid #2A2C2E;background:#141516;top:-1px;}"
        "QTabBar{background:transparent;}"
        "QTabBar::tab{background:#1B1C1D;color:#9A9DA1;padding:6px 16px;"
        "border:1px solid #2A2C2E;border-bottom:none;font-size:12px;font-weight:600;}"
        "QTabBar::tab:selected{background:#23403C;color:#F0F0F0;}"
        "QTabBar::tab:hover{color:#FFFFFF;}"));
    // Audio settings are taller than a small laptop window: scroll the whole tab instead of
    // squeezing rows together (which clipped labels and controls).
    auto* audioScroll = new QScrollArea(tabs_);
    audioScroll->setWidgetResizable(true);
    audioScroll->setFrameShape(QFrame::NoFrame);
    audioScroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    auto* audioPage = new QWidget(audioScroll);
    auto* audioLayout = new QVBoxLayout(audioPage);
    audioLayout->setContentsMargins(10, 10, 10, 10);
    audioLayout->setSpacing(8);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    audioLayout->addLayout(form);

    monitorDevice_ = new QComboBox(audioPage);
    monitorDevice_->setMinimumWidth(340);
    monitorDevice_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    monitorDevice_->setMinimumContentsLength(24);
    backendBox_ = new QComboBox(audioPage);
#if defined(__APPLE__)
    backendBox_->addItem(QStringLiteral("OBS / CoreAudio (native)"), QStringLiteral("obs"));
#else
    backendBox_->addItem(QStringLiteral("OBS / WASAPI (compatible)"), QStringLiteral("obs"));
    backendBox_->addItem(QStringLiteral("ASIO (low latency / external soundcard)"),
                         QStringLiteral("asio"));
#endif
    form->insertRow(0, QStringLiteral("Audio backend"), backendBox_);

    form->addRow(QStringLiteral("Monitor / output device"), monitorDevice_);

    asioDevice_ = new QComboBox(audioPage);
    asioDevice_->setMinimumWidth(340);
    asioSampleRate_ = new QComboBox(audioPage);
    asioSampleRate_->addItem(QStringLiteral("44.1 kHz"), 44100);
    asioSampleRate_->addItem(QStringLiteral("48 kHz"), 48000);
    asioSampleRate_->addItem(QStringLiteral("96 kHz"), 96000);
    asioBufferFrames_ = new QComboBox(audioPage);
    for (const int frames : {64, 128, 256, 512, 1024})
        asioBufferFrames_->addItem(QString::number(frames) + QStringLiteral(" samples"), frames);
#if !defined(__APPLE__)
    // ASIO SDK is a proprietary Windows build option; macOS uses CoreAudio/OBS.
    form->addRow(QStringLiteral("ASIO device"), asioDevice_);
    form->addRow(QStringLiteral("Sample rate"), asioSampleRate_);
    form->addRow(QStringLiteral("Buffer size"), asioBufferFrames_);
#else
    // Not in the macOS form; hide the unparented-to-layout widgets so they never paint at
    // the page origin on top of the "Audio backend" row.
    asioDevice_->hide();
    asioSampleRate_->hide();
    asioBufferFrames_->hide();
#endif
    latencyState_ = new QLabel(audioPage);
    latencyState_->setWordWrap(true);
    ui::applyStoredStyle(latencyState_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    form->addRow(QStringLiteral("Estimated latency"), latencyState_);
    connect(backendBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { refreshLatencyEstimate(); });
    connect(asioBufferFrames_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { refreshLatencyEstimate(); });
    connect(asioSampleRate_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { refreshLatencyEstimate(); });

    auto* asioInputLabel = new QLabel(QStringLiteral("Input Configuration"), audioPage);
    ui::applyStoredStyle(asioInputLabel, QStringLiteral("font-weight:600;color:#E8FFF8;"));
    asioInputList_ = new QListWidget(audioPage);
    asioInputList_->setMaximumHeight(90);
    auto* asioOutputLabel = new QLabel(QStringLiteral("Output Configuration"), audioPage);
    ui::applyStoredStyle(asioOutputLabel, QStringLiteral("font-weight:600;color:#E8FFF8;"));
    asioOutputList_ = new QListWidget(audioPage);
    asioOutputList_->setMaximumHeight(120);
#if !defined(__APPLE__)
    audioLayout->addWidget(asioInputLabel);
    audioLayout->addWidget(asioInputList_);
    audioLayout->addWidget(asioOutputLabel);
    audioLayout->addWidget(asioOutputList_);
#else
    // ASIO backend is not available on macOS; keep the widgets for shared code paths but
    // do not show empty configuration boxes in the Audio tab.
    asioInputLabel->hide();
    asioInputList_->hide();
    asioOutputLabel->hide();
    asioOutputList_->hide();
#endif

    inputDevice_ = new QComboBox(audioPage);
    inputDevice_->setMinimumWidth(340);
    inputDevice_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    inputDevice_->setMinimumContentsLength(24);
    form->addRow(QStringLiteral("Audio input device"), inputDevice_);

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
    ui::applyStoredStyle(monitoringState_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    audioLayout->addWidget(monitoringState_);

    auto* note = new QLabel(
        QStringLiteral("Monitor / output device is what you hear from Rona. Use Audio input "
                       "device to pick the capture source used by Audio Input clips."),
        audioPage);
    note->setWordWrap(true);
    ui::applyStoredStyle(note, QStringLiteral("color:#6E6E73;font-size:10px;"));
    audioLayout->addWidget(note);
    audioLayout->addStretch();

    status_ = new QLabel(audioPage);
    status_->setWordWrap(true);
    ui::applyStoredStyle(status_, QStringLiteral("color:#80FFD2;font-size:10px;"));
    audioLayout->addWidget(status_);

    audioScroll->setWidget(audioPage);
    tabs_->addTab(audioScroll, QStringLiteral("Audio"));

    // --- Features: Appearance + core/add-on modules + future analyzer --------
    // One place for feature tuning (theme, optional engines, and future performance
    // analyzer / add-on manager). Core Audio & Video Mixer + Visual Effects stay on.
    auto* featuresScroll = new QScrollArea(tabs_);
    featuresScroll->setWidgetResizable(true);
    featuresScroll->setFrameShape(QFrame::NoFrame);
    featuresScroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    featuresPage_ = new QWidget(featuresScroll);
    auto* featuresLayout = new QVBoxLayout(featuresPage_);
    featuresLayout->setContentsMargins(10, 10, 10, 10);
    featuresLayout->setSpacing(6);

    auto addFeatureSectionTitle = [&](const QString& text) {
        auto* label = new QLabel(text, featuresPage_);
        ui::applyStoredStyle(label,
                             QStringLiteral("font-weight:600;font-size:11px;color:#E8FFF8;"));
        featuresLayout->addWidget(label);
    };
    auto addFeatureNote = [&](const QString& text) {
        auto* note = new QLabel(text, featuresPage_);
        note->setWordWrap(true);
        ui::applyStoredStyle(note, QStringLiteral("color:#8E8E93;font-size:10px;"));
        featuresLayout->addWidget(note);
    };

    addFeatureSectionTitle(QStringLiteral("Appearance"));
    auto* appearanceForm = new QFormLayout();
    appearanceForm->setLabelAlignment(Qt::AlignLeft);
    appearanceForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    appearanceForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    appearanceForm->setContentsMargins(0, 0, 0, 0);
    featuresLayout->addLayout(appearanceForm);
    themeBox_ = new QComboBox(featuresPage_);
    themeBox_->setMinimumWidth(340);
    themeBox_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    themeBox_->setMinimumContentsLength(24);
    refreshThemeCombo(QString());
    appearanceForm->addRow(QStringLiteral("Application theme"), themeBox_);
    auto* themeButtonRow = new QHBoxLayout();
    themeButtonRow->setSpacing(6);
    auto* customizeTheme = new QPushButton(QStringLiteral("Customize Theme..."), featuresPage_);
    customizeTheme->setToolTip(QStringLiteral(
        "Edit warna tema aktif menjadi tema custom milik Anda, atau pilih tema bawaan lalu "
        "buat versi custom baru. Tema custom disimpan di themes.json dan muncul di menu Theme."));
    themeButtonRow->addWidget(customizeTheme);
    themeButtonRow->addStretch();
    featuresLayout->addLayout(themeButtonRow);
    addFeatureNote(QStringLiteral(
        "Rona Monochrome is the default theme. Switch to Resolume Arena, Ableton, or another "
        "built-in palette, or click Customize Theme to create/edit your own colour version "
        "(saved in themes.json). Theme changes apply immediately and are saved in "
        "preferences.json; built-in themes are never modified."));
    featuresLayout->addSpacing(6);

    addFeatureSectionTitle(QStringLiteral("Core Foundation \u2014 always on"));
    auto* coreMixer = new QLabel(
        QStringLiteral("Audio & Video Mixer \u2014 clip playback, routing, buses and mixing"),
        featuresPage_);
    ui::applyStoredStyle(coreMixer, QStringLiteral("color:#C8C8C8;font-size:11px;"));
    featuresLayout->addWidget(coreMixer);
    auto* coreEffects = new QLabel(
        QStringLiteral("Visual Effects \u2014 clip, layer and composition effect chains"),
        featuresPage_);
    ui::applyStoredStyle(coreEffects, QStringLiteral("color:#C8C8C8;font-size:11px;"));
    featuresLayout->addWidget(coreEffects);
    addFeatureNote(QStringLiteral(
        "This is RONA's base: the audio/video mixer and visual effects are always active. "
        "Options below only toggle additional modules."));
    featuresLayout->addSpacing(6);

    addFeatureSectionTitle(QStringLiteral("Additional Features"));
    enable3D_ = new QCheckBox(
        QStringLiteral("Enable 3D Engine (Node Editor 3D modules)"), featuresPage_);
    enable3D_->setToolTip(QStringLiteral(
        "Enable the standalone Direct3D 11 / Metal 3D engine used by the 3D nodes. When disabled, "
        "3D nodes are hidden from the Node Editor palette and render3d outputs transparent."));
    enable3D_->setChecked(Preferences::instance().video.enable3D);
    featuresLayout->addWidget(enable3D_);
    addFeatureNote(QStringLiteral(
        "Disable to keep 3D rendering inactive on low-power machines. Existing graphs with "
        "3D nodes still open safely until re-enabled."));

    timelineEditor_ = new QCheckBox(
        QStringLiteral("Enable Timeline Editor (Timeline dock, transport & MCP timeline commands)"),
        featuresPage_);
    timelineEditor_->setObjectName(QStringLiteral("timelineEditorCheck"));
    timelineEditor_->setToolTip(QStringLiteral(
        "On = Timeline panel, arm/focus and timeline.* commands are available. Off = Timeline "
        "dock and Panels entry are hidden and timeline commands are rejected; Session grid, "
        "layers, clips and audio/video keep working. Saved projects are unchanged."));
    timelineEditor_->setChecked(Preferences::instance().timeline.editorEnabled);
    featuresLayout->addWidget(timelineEditor_);
    addFeatureNote(QStringLiteral(
        "Disable when Timeline editing is not needed to free workspace; re-enable any time "
        "without restarting."));
    featuresLayout->addSpacing(6);

    nodeEditor_ = new QCheckBox(
        QStringLiteral("Enable Node Editor (node graph authoring)"), featuresPage_);
    nodeEditor_->setObjectName(QStringLiteral("nodeEditorCheck"));
    nodeEditor_->setToolTip(QStringLiteral(
        "On = Open/Edit Nodes menu actions, double-click node clips and Node Editor buttons "
        "work. Off = open Node Editor windows are closed and authoring entry points are "
        "hidden; existing node/ClipGraph clips keep rendering and playing."));
    nodeEditor_->setChecked(Preferences::instance().nodeEditor.enabled);
    featuresLayout->addWidget(nodeEditor_);
    addFeatureNote(QStringLiteral(
        "Disable when node graph authoring is not needed; saved node-composition clips keep "
        "rendering normally. Re-enable any time without restarting."));
    featuresLayout->addSpacing(6);

    midiDaw_ = new QCheckBox(
        QStringLiteral("Enable MIDI DAW (MIDI clips, internal instruments, VST instruments)"),
        featuresPage_);
    midiDaw_->setToolTip(QStringLiteral(
        "Off = MIDI clips and instrument/VST tracks are deactivated, the MIDI Clip panel is "
        "hidden and DAW MIDI/instrument node modules are removed from the palette. Video, "
        "audio FX and 3D keep working; existing projects are unchanged."));
    midiDaw_->setChecked(Preferences::instance().daw.enabled);
    featuresLayout->addWidget(midiDaw_);
    addFeatureNote(QStringLiteral(
        "Disable when the MIDI DAW/instrument foundation is not needed; video, audio mixer, "
        "visual effects and 3D keep running. Saved projects are left untouched."));
    featuresLayout->addSpacing(6);

    mainPanelPosition_ = new QCheckBox(
        QStringLiteral("Dock main panels (Dashboard / Timeline) at the bottom (footer)"),
        featuresPage_);
    mainPanelPosition_->setObjectName(QStringLiteral("mainPanelPositionCheck"));
    mainPanelPosition_->setToolTip(QStringLiteral(
        "Off (default): Dashboard and Timeline dock at the top of the window. "
        "On: they dock at the bottom as a footer. Applied when Preferences closes."));
    {
        QSettings layoutSettings(
            QDir(rona::Paths::settingsDir()).filePath(QStringLiteral("layout.ini")),
            QSettings::IniFormat);
        mainPanelPosition_->setChecked(
            layoutSettings.value(QStringLiteral("mainPanelPosition"), 0).toInt() == 1);
    }
    featuresLayout->addWidget(mainPanelPosition_);
    addFeatureNote(QStringLiteral(
        "Move the Dashboard and Timeline panels between the top and bottom dock areas; "
        "the choice is remembered in layout.ini."));
    featuresLayout->addSpacing(6);

    addFeatureSectionTitle(QStringLiteral("Performance & Add-ons"));
    addFeatureNote(QStringLiteral(
        "System analysis (CPU, RAM, GPU and audio device) and add-on/plugin management will "
        "live on this tab. The analyzer will recommend which optional features to enable or "
        "disable so RONA matches this computer's performance."));
    featuresLayout->addStretch();
    featuresScroll->setWidget(featuresPage_);
    tabs_->addTab(featuresScroll, QStringLiteral("Features"));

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
    connect(customizeTheme, &QPushButton::clicked, this, [this] {
        const QString currentId =
            themeBox_ ? themeBox_->currentData().toString() : currentThemeId();
        const QString existing = isCustomTheme(currentId) ? currentId : QString();
        ThemeEditorDialog editor(currentId, existing, this);
        if (editor.exec() != QDialog::Accepted) return;
        const QString savedId = editor.savedThemeId();
        if (savedId.isEmpty()) return;
        refreshThemeCombo(savedId);
        Preferences::instance().theme = savedId.toStdString();
        Preferences::instance().save();
        if (onThemeChanged_)
            onThemeChanged_(savedId);
        else
            setTheme(savedId);
    });

    // --- Video: composition canvas + output sharing (Spout/Syphon) ----------
    auto* videoScroll = new QScrollArea(tabs_);
    videoScroll->setWidgetResizable(true);
    videoScroll->setFrameShape(QFrame::NoFrame);
    videoScroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    videoPage_ = new QWidget(videoScroll);
    auto* videoLayout = new QVBoxLayout(videoPage_);
    videoLayout->setContentsMargins(10, 10, 10, 10);
    videoLayout->setSpacing(8);

    auto videoSectionTitle = [&](const QString& text) {
        auto* label = new QLabel(text, videoPage_);
        ui::applyStoredStyle(label,
                             QStringLiteral("font-weight:600;font-size:11px;color:#E8FFF8;"));
        videoLayout->addWidget(label);
    };
    auto videoNote = [&](const QString& text) {
        auto* note = new QLabel(text, videoPage_);
        note->setWordWrap(true);
        ui::applyStoredStyle(note, QStringLiteral("color:#6E6E73;font-size:10px;"));
        videoLayout->addWidget(note);
    };

    videoSectionTitle(QStringLiteral("Composition Canvas"));
    auto* canvasForm = new QFormLayout();
    canvasForm->setLabelAlignment(Qt::AlignLeft);
    canvasForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    canvasForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    canvasForm->setContentsMargins(0, 0, 0, 0);
    videoLayout->addLayout(canvasForm);

    canvasPreset_ = new QComboBox(videoPage_);
    canvasPreset_->setObjectName(QStringLiteral("canvasPresetCombo"));
    canvasPreset_->setMinimumWidth(260);
    canvasPreset_->addItem(QStringLiteral("16:9   1920 x 1080 (Full HD)"), QSize(1920, 1080));
    canvasPreset_->addItem(QStringLiteral("16:9   1280 x 720 (HD)"), QSize(1280, 720));
    canvasPreset_->addItem(QStringLiteral("16:9   2560 x 1440 (QHD)"), QSize(2560, 1440));
    canvasPreset_->addItem(QStringLiteral("16:9   3840 x 2160 (4K UHD)"), QSize(3840, 2160));
    canvasPreset_->addItem(QStringLiteral("9:16   1080 x 1920 (Vertical)"), QSize(1080, 1920));
    canvasPreset_->addItem(QStringLiteral("4:3    1440 x 1080"), QSize(1440, 1080));
    canvasPreset_->addItem(QStringLiteral("1:1    1080 x 1080 (Square)"), QSize(1080, 1080));
    canvasPreset_->addItem(QStringLiteral("21:9   2560 x 1080 (Ultrawide)"), QSize(2560, 1080));
    canvasPreset_->addItem(QStringLiteral("Custom"), QVariant());
    canvasForm->addRow(QStringLiteral("Preset"), canvasPreset_);

    auto* canvasSizeRow = new QWidget(videoPage_);
    auto* canvasSizeLayout = new QHBoxLayout(canvasSizeRow);
    canvasSizeLayout->setContentsMargins(0, 0, 0, 0);
    canvasSizeLayout->setSpacing(6);
    canvasWidth_ = new QSpinBox(canvasSizeRow);
    canvasWidth_->setObjectName(QStringLiteral("canvasWidthSpin"));
    canvasWidth_->setRange(16, 7680);
    canvasWidth_->setValue(std::clamp(canvasWidth, 16, 7680));
    canvasWidth_->setSuffix(QStringLiteral(" px"));
    canvasHeight_ = new QSpinBox(canvasSizeRow);
    canvasHeight_->setObjectName(QStringLiteral("canvasHeightSpin"));
    canvasHeight_->setRange(16, 4320);
    canvasHeight_->setValue(std::clamp(canvasHeight, 16, 4320));
    canvasHeight_->setSuffix(QStringLiteral(" px"));
    canvasSizeLayout->addWidget(canvasWidth_, 1);
    auto* times = new QLabel(QStringLiteral("x"), canvasSizeRow);
    canvasSizeLayout->addWidget(times);
    canvasSizeLayout->addWidget(canvasHeight_, 1);
    canvasForm->addRow(QStringLiteral("Resolution"), canvasSizeRow);

    canvasInfo_ = new QLabel(videoPage_);
    canvasInfo_->setWordWrap(true);
    ui::applyStoredStyle(canvasInfo_, QStringLiteral("color:#80FFD2;font-size:10px;"));
    videoLayout->addWidget(canvasInfo_);
    videoNote(QStringLiteral(
        "Project canvas resolution (Composition > Canvas). Applying updates the current "
        "project canvas and keeps every layer's normalised position/scale."));

    connect(canvasPreset_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { syncCanvasControlsFromPreset(); });
    connect(canvasWidth_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { syncCanvasPresetFromSize(); });
    connect(canvasHeight_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { syncCanvasPresetFromSize(); });

    // Video output sharing (Spout2 on Windows, Syphon on macOS).
    auto* shareFrame = new QFrame(videoPage_);
    shareFrame->setFrameShape(QFrame::HLine);
    shareFrame->setStyleSheet(QStringLiteral("color:#2A2C2E;"));
    videoLayout->addWidget(shareFrame);
    videoSectionTitle(QStringLiteral("Video Output Sharing"));

    auto* videoForm = new QFormLayout();
    videoForm->setLabelAlignment(Qt::AlignLeft);
    videoForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    videoForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    videoForm->setContentsMargins(0, 0, 0, 0);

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
    videoLayout->addLayout(videoForm);
#if defined(RONA_HAVE_DISPLAY)
    stageOutputEnabled_ = new QCheckBox(
        QStringLiteral("Enable Output to Stage (send the final composition to Rona Display)"),
        videoPage_);
    stageOutputEnabled_->setObjectName(QStringLiteral("stageOutputEnabledCheck"));
    stageOutputEnabled_->setToolTip(QStringLiteral(
        "Publishes the composed program frame over shared memory so Rona Display "
        "(standalone or Advanced Display) can receive it as the Rona input."));
#endif
    spoutEnabled_ = new QCheckBox(shareToggle, videoPage_);
    spoutName_ = new QLineEdit(videoPage_);
    spoutName_->setMinimumWidth(260);
    spoutName_->setMaxLength(255);
    spoutName_->setPlaceholderText(QStringLiteral("Rona Output"));
#if defined(RONA_HAVE_DISPLAY)
    videoForm->addRow(QStringLiteral("Output to Stage"), stageOutputEnabled_);
#endif
    videoForm->addRow(shareLabel, spoutEnabled_);
    videoForm->addRow(QStringLiteral("Sender name"), spoutName_);

#if defined(RONA_HAVE_DISPLAY)
    stageOutputStatus_ = new QLabel(videoPage_);
    stageOutputStatus_->setWordWrap(true);
    ui::applyStoredStyle(stageOutputStatus_, QStringLiteral("color:%1;font-size:11px;")
                                                  .arg(ui::token("accent").name()));
    videoLayout->addWidget(stageOutputStatus_);

    auto* stageOutputNote = new QLabel(
        QStringLiteral("Output to Stage shares the composed program frame with Rona Display "
                       "on this PC. In Rona Display, select \"Rona (default)\" as the "
                       "input; the standalone app listens on the Rona Output receiver."),
        videoPage_);
    stageOutputNote->setWordWrap(true);
    ui::applyStoredStyle(stageOutputNote, QStringLiteral("color:%1;font-size:10px;")
                                              .arg(ui::token("text.muted").name()));
    videoLayout->addWidget(stageOutputNote);
#endif

    spoutStatus_ = new QLabel(videoPage_);
    spoutStatus_->setWordWrap(true);
    ui::applyStoredStyle(spoutStatus_, QStringLiteral("color:#80FFD2;font-size:11px;"));
    videoLayout->addWidget(spoutStatus_);

    auto* spoutNote = new QLabel(shareNoteText, videoPage_);
    spoutNote->setWordWrap(true);
    ui::applyStoredStyle(spoutNote, QStringLiteral("color:#6E6E73;font-size:10px;"));
    videoLayout->addWidget(spoutNote);
    videoLayout->addStretch();
    videoScroll->setWidget(videoPage_);
    tabs_->addTab(videoScroll, QStringLiteral("Video"));

    buildAddonsPage();

    appliedCanvasWidth_ = canvasWidth_->value();
    appliedCanvasHeight_ = canvasHeight_->value();
    syncCanvasPresetFromSize();
    if (canvasInfo_)
        canvasInfo_->setText(QStringLiteral("Current project canvas: %1 x %2 px")
                                 .arg(appliedCanvasWidth_)
                                 .arg(appliedCanvasHeight_));

#if defined(RONA_HAVE_DISPLAY)
    connect(stageOutputEnabled_, &QCheckBox::toggled, this,
            [this](bool) { refreshSpoutStatus(); });
#endif
    connect(spoutEnabled_, &QCheckBox::toggled, this, [this](bool on) {
        if (spoutName_) spoutName_->setEnabled(on);
    });

    auto* spoutTimer = new QTimer(this);
    connect(spoutTimer, &QTimer::timeout, this, [this] { refreshSpoutStatus(); });
    spoutTimer->start(500);

    root->addWidget(tabs_, 1);

    auto* dialogButtons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
    connect(dialogButtons, &QDialogButtonBox::accepted, this, [this] {
        if (apply()) {
            accept();
        }
    });
    connect(dialogButtons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (QPushButton* applyButton = dialogButtons->button(QDialogButtonBox::Apply))
        connect(applyButton, &QPushButton::clicked, this, [this] { apply(); });
    root->addWidget(dialogButtons);

    connect(refresh, &QPushButton::clicked, this, [this] { refreshDevices(); });
    connect(test, &QPushButton::clicked, this,
            [] { render::AudioEngine::instance().playTestTone(); });

    refreshDevices();
    if (spoutEnabled_) {
        const auto& videoPrefs = Preferences::instance().video;
#if defined(RONA_HAVE_DISPLAY)
        if (stageOutputEnabled_) stageOutputEnabled_->setChecked(videoPrefs.stageOutputEnabled);
#endif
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
                                   "Check the selected output device."));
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
    // Test hook: capture every Preferences tab to PNG for visual clipping checks.
    if (const QByteArray capture = qgetenv("RONA_PREF_CAPTURE"); !capture.isEmpty()) {
        QTimer::singleShot(700, this, [this, capture] {
            const QString base = QString::fromUtf8(capture);
            for (int i = 0; i < tabs_->count(); ++i) {
                tabs_->setCurrentIndex(i);
                QCoreApplication::processEvents();
                grab().save(base + QStringLiteral("_") + QString::number(i) + QStringLiteral(".png"));
            }
            accept();
        });
    }
}

void PreferencesDialog::buildAddonsPage() {
    auto* addonsScroll = new QScrollArea(tabs_);
    addonsScroll->setObjectName(QStringLiteral("addonsScroll"));
    addonsScroll->setWidgetResizable(true);
    addonsScroll->setFrameShape(QFrame::NoFrame);
    addonsScroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    addonsPage_ = new QWidget(addonsScroll);
    auto* layout = new QVBoxLayout(addonsPage_);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto* heading = new QLabel(QStringLiteral("Add-ons"), addonsPage_);
    heading->setStyleSheet(QStringLiteral("color:#E8FFF8;font-size:14px;font-weight:600;"));
    layout->addWidget(heading);

    auto* note = new QLabel(
        QStringLiteral("Install dan hapus add-on langsung di dalam RONA. Paket katalog "
                       "diunduh resmi dan diverifikasi SHA-256, atau install file .zip lokal "
                       "berisi rona-addon.json (seperti add-on Blender). Semua diekstrak ke "
                       "folder pengguna RONA - tanpa installer sistem dan tanpa izin admin."),
        addonsPage_);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:11px;"));
    layout->addWidget(note);

    if (!addonManager_) {
        auto* missing = new QLabel(QStringLiteral("Add-on Manager tidak tersedia."), addonsPage_);
        missing->setStyleSheet(QStringLiteral("color:#FFB86B;font-size:11px;"));
        layout->addWidget(missing);
        layout->addStretch(1);
        addonsScroll->setWidget(addonsPage_);
        tabs_->addTab(addonsScroll, QStringLiteral("Add-ons"));
        return;
    }

    auto* installRow = new QHBoxLayout();
    auto* installZip = new QPushButton(QStringLiteral("Install from ZIP..."), addonsPage_);
    installZip->setObjectName(QStringLiteral("installAddonZipButton"));
    installZip->setCursor(Qt::PointingHandCursor);
    installZip->setStyleSheet(addonSecondaryStyle());
    installZip->setToolTip(QStringLiteral(
        "Pilih file .zip berisi rona-addon.json untuk dipasang sebagai add-on lokal."));
    installRow->addWidget(installZip);
    installRow->addStretch(1);
    layout->addLayout(installRow);
    connect(installZip, &QPushButton::clicked, this, [this] {
        if (!addonManager_) return;
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Install Add-on from ZIP"), QString(),
            QStringLiteral("Rona Add-on (*.zip);;All files (*)"));
        if (path.isEmpty()) return;
        QString error;
        if (!addonManager_->installLocalZip(path, &error)) {
            QMessageBox::warning(
                this, QStringLiteral("Install Add-on"),
                error.isEmpty() ? QStringLiteral("Gagal memasang add-on dari ZIP.") : error);
            return;
        }
        rebuildAddonCards();
    });

    addonsListHost_ = new QWidget(addonsPage_);
    addonsListLayout_ = new QVBoxLayout(addonsListHost_);
    addonsListLayout_->setContentsMargins(0, 0, 0, 0);
    addonsListLayout_->setSpacing(10);
    layout->addWidget(addonsListHost_);
    layout->addStretch(1);
    addonsScroll->setWidget(addonsPage_);
    tabs_->addTab(addonsScroll, QStringLiteral("Add-ons"));

    addonManager_->loadCatalog();
    connect(addonManager_, &platform::AddonManager::changed, this,
            [this](const QString&) {
                if (!addonManager_) return;
                for (const auto& view : addonManager_->entries()) {
                    if (!addonRows_.contains(view.id)) {
                        rebuildAddonCards();
                        return;
                    }
                }
                refreshAllAddonRows();
            });
    connect(addonManager_, &platform::AddonManager::progress, this,
            [this](const QString& id, int percent, const QString& message) {
                auto it = addonRows_.find(id);
                if (it == addonRows_.end()) return;
                it->lastMessage = message;
                it->lastPercent = percent;
                if (it->progressBar) it->progressBar->setValue(percent);
                refreshAllAddonRows();
            });
    rebuildAddonCards();
}

void PreferencesDialog::rebuildAddonCards() {
    if (!addonManager_ || !addonsListLayout_) return;
    addonRows_.clear();
    while (QLayoutItem* item = addonsListLayout_->takeAt(0)) {
        if (QWidget* widget = item->widget()) widget->deleteLater();
        delete item;
    }
    const std::vector<platform::AddonManager::ViewState> views = addonManager_->entries();
    if (views.empty()) {
        auto* empty = new QLabel(
            QStringLiteral("Katalog add-on kosong. Gunakan Install from ZIP... untuk add-on lokal."),
            addonsListHost_);
        empty->setWordWrap(true);
        empty->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:11px;"));
        addonsListLayout_->addWidget(empty);
        return;
    }
    for (const auto& view : views) {
        AddonRow row;
        auto* card = new QFrame(addonsListHost_);
        card->setObjectName(QStringLiteral("addonCard"));
        card->setStyleSheet(QStringLiteral(
            "QFrame#addonCard{background:#1A1B1D;border:1px solid #2A2C2E;border-radius:8px;}"));
        row.card = card;

        auto* cardLayout = new QHBoxLayout(card);
        cardLayout->setContentsMargins(14, 12, 14, 12);
        cardLayout->setSpacing(14);

        row.icon = new QLabel(view.name.left(2).toUpper(), card);
        row.icon->setFixedSize(44, 44);
        row.icon->setAlignment(Qt::AlignCenter);
        row.icon->setStyleSheet(QStringLiteral(
            "background:#23403C;border:1px solid #345A54;border-radius:8px;"
            "color:#E8FFF8;font-size:14px;font-weight:700;"));
        cardLayout->addWidget(row.icon, 0, Qt::AlignTop);

        auto* info = new QVBoxLayout();
        info->setSpacing(4);
        row.title = new QLabel(card);
        row.title->setStyleSheet(QStringLiteral("color:#F0FFF9;font-size:14px;font-weight:600;"));
        row.meta = new QLabel(card);
        row.meta->setWordWrap(true);
        row.meta->setStyleSheet(QStringLiteral("color:#9A9DA1;font-size:11px;"));
        row.description = new QLabel(card);
        row.description->setWordWrap(true);
        row.description->setStyleSheet(QStringLiteral("color:#D5D8DB;font-size:12px;"));
        row.details = new QLabel(card);
        row.details->setWordWrap(true);
        row.details->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
        row.installedPath = new QLabel(card);
        row.installedPath->setWordWrap(true);
        row.installedPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row.installedPath->setStyleSheet(QStringLiteral("color:#80FFD2;font-size:10px;"));
        row.status = new QLabel(card);
        row.status->setWordWrap(true);
        row.status->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:11px;"));
        row.progressBar = new QProgressBar(card);
        row.progressBar->setRange(0, 100);
        row.progressBar->setValue(0);
        row.progressBar->setTextVisible(false);
        row.progressBar->setFixedHeight(6);
        row.progressBar->setStyleSheet(QStringLiteral(
            "QProgressBar{background:#111213;border:1px solid #2A2C2E;border-radius:3px;}"
            "QProgressBar::chunk{background:#4FD1B5;border-radius:3px;}"));

        info->addWidget(row.title);
        info->addWidget(row.meta);
        info->addWidget(row.description);
        info->addWidget(row.details);
        info->addWidget(row.installedPath);
        info->addWidget(row.progressBar);
        info->addWidget(row.status);
        cardLayout->addLayout(info, 1);

        auto* actions = new QVBoxLayout();
        actions->setSpacing(6);
        actions->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
        row.action = new QPushButton(QStringLiteral("Install"), card);
        row.action->setFixedWidth(112);
        row.action->setCursor(Qt::PointingHandCursor);
        row.action->setStyleSheet(addonActionStyle());
        row.toggle = new QPushButton(QStringLiteral("Disable"), card);
        row.toggle->setFixedWidth(112);
        row.toggle->setCursor(Qt::PointingHandCursor);
        row.toggle->setStyleSheet(addonSecondaryStyle());
        row.toggle->hide();
        row.open = new QPushButton(QStringLiteral("Open"), card);
        row.open->setFixedWidth(112);
        row.open->setCursor(Qt::PointingHandCursor);
        row.open->setStyleSheet(addonSecondaryStyle());
        row.open->hide();
        actions->addWidget(row.action);
        actions->addWidget(row.toggle);
        actions->addWidget(row.open);
        cardLayout->addLayout(actions, 0);
        addonsListLayout_->addWidget(card);

        const QString id = view.id;
        connect(row.action, &QPushButton::clicked, this, [this, id] {
            if (!addonManager_) return;
            const auto current = addonManager_->entry(id);
            if (current.busy) {
                addonManager_->cancel(id);
            } else if (current.installed) {
                const auto answer = QMessageBox::question(
                    this, QStringLiteral("Uninstall Add-on"),
                    QStringLiteral("Hapus add-on %1 dari RONA?\n\nHanya folder add-on milik RONA "
                                   "yang dihapus; plugin VST/AU yang sudah terpasang di sistem "
                                   "tidak ikut dihapus.")
                        .arg(current.name),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                if (answer == QMessageBox::Yes) addonManager_->uninstall(id);
            } else if (current.assetAvailable) {
                addonManager_->install(id);
            }
        });
        connect(row.toggle, &QPushButton::clicked, this, [this, id] {
            if (!addonManager_) return;
            const auto current = addonManager_->entry(id);
            addonManager_->setEnabled(id, !current.enabled);
        });
        connect(row.open, &QPushButton::clicked, this, [this, id] {
            if (addonManager_) addonManager_->openAddon(id);
        });
        addonRows_.insert(id, row);
    }
    refreshAllAddonRows();
}

void PreferencesDialog::refreshAddonRow(const QString& id) {
    if (!addonManager_) return;
    auto it = addonRows_.find(id);
    if (it == addonRows_.end()) return;
    AddonRow& row = it.value();
    const auto view = addonManager_->entry(id);

    row.title->setText(QStringLiteral("%1  v%2").arg(view.name, view.version));

    QStringList metaParts;
    if (!view.author.isEmpty()) metaParts << QStringLiteral("oleh %1").arg(view.author);
    if (!view.license.isEmpty()) metaParts << view.license;
    if (!view.platform.isEmpty()) metaParts << view.platform;
    if (view.local) metaParts << QStringLiteral("Lokal");
    if (view.assetAvailable) metaParts << formatAddonSize(view.assetSize);
    row.meta->setText(metaParts.join(QStringLiteral(" · ")));
    row.description->setText(view.description);

    QString details;
    if (view.local) {
        details = QStringLiteral("Add-on lokal (%1)")
                      .arg(view.kind.isEmpty() ? QStringLiteral("addon-content") : view.kind);
    } else {
        details = view.assetAvailable
                      ? QStringLiteral("Paket: %1 (%2)")
                            .arg(view.assetFile, formatAddonSize(view.assetSize))
                      : QStringLiteral("Tidak ada paket untuk platform %1").arg(view.platform);
    }
    if (!view.homepage.isEmpty())
        details += QStringLiteral(" - Sumber: %1").arg(view.homepage);
    row.details->setText(details);

    row.installedPath->setVisible(view.installed);
    if (view.installed) {
        row.installedPath->setText(
            QStringLiteral("Terpasang di: %1").arg(QDir::toNativeSeparators(view.installedPath)));
    }

    if (!view.busy) row.lastPercent = 0;
    row.progressBar->setVisible(view.busy);
    if (view.busy) {
        const int percent = std::clamp(std::max(view.progress, row.lastPercent), 0, 100);
        row.progressBar->setValue(percent);
    }

    QString statusText;
    QString statusColor = QStringLiteral("#8E8E93");
    if (!view.error.isEmpty()) {
        statusText = view.error;
        statusColor = QStringLiteral("#FF8A8A");
    } else if (view.busy) {
        statusText = !view.statusText.isEmpty()
                         ? view.statusText
                         : (row.lastMessage.isEmpty() ? QStringLiteral("Memproses…")
                                                      : row.lastMessage);
        statusColor = QStringLiteral("#80FFD2");
    } else if (view.installed) {
        statusText = view.enabled
                         ? QStringLiteral("Terpasang (v%1)").arg(view.installedVersion)
                         : QStringLiteral("Terpasang (v%1) - dinonaktifkan")
                               .arg(view.installedVersion);
        statusColor = view.enabled ? QStringLiteral("#80FFD2") : QStringLiteral("#FFB86B");
    } else if (!view.assetAvailable) {
        statusText = QStringLiteral("Tidak tersedia untuk platform %1").arg(view.platform);
        statusColor = QStringLiteral("#FFB86B");
    } else {
        statusText = QStringLiteral("Belum terpasang");
    }
    row.status->setText(statusText);
    row.status->setStyleSheet(QStringLiteral("color:%1;font-size:11px;").arg(statusColor));

    row.action->setText(view.busy ? QStringLiteral("Cancel")
                                  : view.installed ? QStringLiteral("Uninstall")
                                                   : QStringLiteral("Install"));
    const bool anotherJobRunning = addonManager_->busy() && !view.busy;
    row.action->setEnabled(!anotherJobRunning &&
                           (view.busy || view.installed || view.assetAvailable));
    row.toggle->setVisible(view.installed && !view.busy);
    row.toggle->setText(view.enabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
    row.toggle->setEnabled(!anotherJobRunning);
    row.open->setVisible(view.executableFound && !view.busy);
}

void PreferencesDialog::refreshAllAddonRows() {
    for (auto it = addonRows_.constBegin(); it != addonRows_.constEnd(); ++it)
        refreshAddonRow(it.key());
}

void PreferencesDialog::refreshThemeCombo(const QString& selectId) {
    if (!themeBox_) return;
    const QSignalBlocker blocker(themeBox_);
    themeBox_->clear();
    const QString active =
        selectId.trimmed().isEmpty() ? currentThemeId() : selectId.trimmed();
    const auto& themes = availableThemes();
    int selected = 0;
    for (size_t i = 0; i < themes.size(); ++i) {
        QPixmap swatch(14, 14);
        swatch.fill(Qt::transparent);
        {
            QPainter p(&swatch);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(ui::themedColor("#2E2E34"), 1.0));
            p.setBrush(QColor(QLatin1String(themes[i].accentHex)));
            p.drawRoundedRect(QRectF(1.0, 1.0, 12.0, 12.0), 3.0, 3.0);
        }
        const QString id = QString::fromLatin1(themes[i].id);
        QString label = QString::fromLatin1(themes[i].name);
        if (isCustomTheme(id))
            label += QStringLiteral(" (Custom)");
        else if (i == 0)
            label += QStringLiteral(" (Default)");
        themeBox_->addItem(QIcon(swatch), label, id);
        if (id.compare(active, Qt::CaseInsensitive) == 0)
            selected = static_cast<int>(i);
    }
    if (themeBox_->count() > 0) themeBox_->setCurrentIndex(selected);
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
    refreshLatencyEstimate();
}

void PreferencesDialog::refreshLatencyEstimate() {
    if (!latencyState_) return;
    const bool asio = backendBox_->currentData().toString() == QStringLiteral("asio");
    if (asio) {
        const int frames = std::max(1, asioBufferFrames_->currentData().toInt());
        const int rate = std::max(8000, asioSampleRate_->currentData().toInt());
        const int mixFrames = std::clamp(frames, 64, 512);
        const int target = std::clamp(frames + std::max(32, frames / 4), 128, 2048);
        const double deviceMs = static_cast<double>(frames) * 1000.0 / static_cast<double>(rate);
        const double queueMs = static_cast<double>(target) * 1000.0 / 48000.0;
        const double mixerMs = static_cast<double>(mixFrames) * 1000.0 / 48000.0;
        const double total = deviceMs + queueMs + mixerMs;
        latencyState_->setText(
            QStringLiteral("ASIO estimate: device %1 ms + queue %2 ms + mixer %3 ms = ~%4 ms")
                .arg(deviceMs, 0, 'f', 1)
                .arg(queueMs, 0, 'f', 1)
                .arg(mixerMs, 0, 'f', 1)
                .arg(total, 0, 'f', 1));
    } else {
        latencyState_->setText(
            audioBackendName() +
            QStringLiteral(": mixer block 512 frames = ~10.7 ms (+ OS device buffering)"));
    }
}

void PreferencesDialog::refreshSpoutStatus() {
#if defined(RONA_HAVE_DISPLAY)
    if (stageOutputStatus_) {
        const bool checked = stageOutputEnabled_ && stageOutputEnabled_->isChecked();
        const bool live = stage::RonaOutputPublisher::instance().enabled();
        if (live) {
            stageOutputStatus_->setText(
                QStringLiteral("Output to Stage: enabled — publishing to Rona Display."));
        } else if (checked) {
            stageOutputStatus_->setText(
                QStringLiteral("Output to Stage: armed — press Apply to start publishing."));
        } else {
            stageOutputStatus_->setText(QStringLiteral("Output to Stage: off."));
        }
    }
#endif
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

void PreferencesDialog::syncCanvasControlsFromPreset() {
    if (!canvasPreset_ || !canvasWidth_ || !canvasHeight_) return;
    const QVariant data = canvasPreset_->currentData();
    if (!data.isValid()) return; // "Custom" keeps the current width/height values
    const QSize size = data.toSize();
    if (!size.isValid()) return;
    {
        const QSignalBlocker blockWidth(canvasWidth_);
        const QSignalBlocker blockHeight(canvasHeight_);
        canvasWidth_->setValue(std::clamp(size.width(), 16, 7680));
        canvasHeight_->setValue(std::clamp(size.height(), 16, 4320));
    }
    if (canvasInfo_)
        canvasInfo_->setText(QStringLiteral("Canvas %1 x %2 px will be applied to the current "
                                            "project")
                                 .arg(canvasWidth_->value())
                                 .arg(canvasHeight_->value()));
}

void PreferencesDialog::syncCanvasPresetFromSize() {
    if (!canvasPreset_ || !canvasWidth_ || !canvasHeight_) return;
    const QSize current(canvasWidth_->value(), canvasHeight_->value());
    int match = -1;
    for (int i = 0; i < canvasPreset_->count(); ++i) {
        const QVariant data = canvasPreset_->itemData(i);
        if (data.isValid() && data.toSize() == current) {
            match = i;
            break;
        }
    }
    if (match < 0) match = canvasPreset_->count() - 1; // "Custom"
    {
        const QSignalBlocker block(canvasPreset_);
        canvasPreset_->setCurrentIndex(match);
    }
    if (canvasInfo_)
        canvasInfo_->setText(QStringLiteral("Canvas %1 x %2 px will be applied to the current "
                                            "project")
                                 .arg(current.width())
                                 .arg(current.height()));
}

bool PreferencesDialog::apply() {
    Preferences& preferences = Preferences::instance();
    if (canvasWidth_ && canvasHeight_) {
        const int width = canvasWidth_->value();
        const int height = canvasHeight_->value();
        if ((width != appliedCanvasWidth_ || height != appliedCanvasHeight_) &&
            onCanvasChanged_) {
            appliedCanvasWidth_ = width;
            appliedCanvasHeight_ = height;
            onCanvasChanged_(width, height);
            if (canvasInfo_)
                canvasInfo_->setText(
                    QStringLiteral("Current project canvas: %1 x %2 px").arg(width).arg(height));
        }
    }
    if (enable3D_) {
        preferences.video.enable3D = enable3D_->isChecked();
        rona::core::setEngine3DEnabled(preferences.video.enable3D);
    }
    if (midiDaw_) {
        preferences.daw.enabled = midiDaw_->isChecked();
        rona::core::setMidiDawEnabled(preferences.daw.enabled);
    }
    if (timelineEditor_) {
        const bool enabled = timelineEditor_->isChecked();
        if (preferences.timeline.editorEnabled != enabled) {
            preferences.timeline.editorEnabled = enabled;
            preferences.save();
        }
    }
    if (nodeEditor_) {
        const bool enabled = nodeEditor_->isChecked();
        if (preferences.nodeEditor.enabled != enabled) {
            preferences.nodeEditor.enabled = enabled;
            preferences.save();
        }
    }
    if (mainPanelPosition_) {
        // Dock placement is a layout concern stored in layout.ini (see MainWindow).
        QSettings layoutSettings(
            QDir(rona::Paths::settingsDir()).filePath(QStringLiteral("layout.ini")),
            QSettings::IniFormat);
        layoutSettings.setValue(QStringLiteral("mainPanelPosition"),
                               mainPanelPosition_->isChecked() ? 1 : 0);
    }
#if defined(RONA_HAVE_DISPLAY)
    if (stageOutputEnabled_) {
        preferences.video.stageOutputEnabled = stageOutputEnabled_->isChecked();
        stage::RonaOutputPublisher::instance().configure(preferences.video.stageOutputEnabled);
        preferences.save();
        refreshSpoutStatus();
    }
#endif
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
            status_->setText(QStringLiteral("No ASIO device selected; using ") + audioBackendName() + QStringLiteral("."));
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
            status_->setText(audioBackendName() + QStringLiteral(" selected, but preferences could not be saved."));
            return false;
        }
        if (render::AudioEngine::instance().switchBackend("obs"))
            status_->setText(audioBackendName() + QStringLiteral(" active — switched live."));
        else
            status_->setText(audioBackendName() + QStringLiteral(" saved. Restart Rona to activate the backend."));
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
            status_->setText(audioBackendName() + QStringLiteral(" selected, but preferences could not be saved."));
            return false;
        }
        if (render::AudioEngine::instance().switchBackend("obs"))
            status_->setText(audioBackendName() + QStringLiteral(" active — switched live."));
        else
            status_->setText(audioBackendName() + QStringLiteral(" saved. Restart Rona to activate the backend."));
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
        status_->setText(audioBackendName() + QStringLiteral(" active — switched live: %1").arg(name));
    else
        status_->setText(QStringLiteral("Output device saved: %1").arg(name));
    return true;
}

void PreferencesDialog::showAppearanceTab() {
    if (!tabs_ || !featuresPage_) return;
    for (int i = 0; i < tabs_->count(); ++i) {
        QWidget* page = tabs_->widget(i);
        if (page == featuresPage_ || (page && page->isAncestorOf(featuresPage_))) {
            tabs_->setCurrentIndex(i);
            return;
        }
    }
}

} // namespace rona::ui
